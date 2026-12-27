#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Bounded policy, not a wire codec. The adapter classifies existing
// supported commands and supplies the bytes; Writer accepts a complete frame
// without waiting for capacity. A future codec can replace that adapter.
namespace command_dispatch {
constexpr size_t MaxPayload = 95;
constexpr uint8_t Capacity = 8;
constexpr uint8_t NoticeCapacity = 16;
constexpr uint32_t PendingMs = 500;
constexpr uint32_t LeaseMs = 1600;
constexpr int Nobody = -1;

enum class Kind : uint8_t {
  Invalid, Connectivity, Stop, DriveLatest, DriveDiscrete, Keepalive,
  Pan, Tilt, Both, CameraRelative, Light, Query
};
enum class Status : uint8_t { Accepted, Connectivity, Busy, Invalid, NotOwner, NoIntent };
enum class Outcome : uint8_t { Written, Superseded, Cancelled, Expired };
inline const char* name(Status s) {
  switch(s) {
    case Status::Accepted: return "accepted";
    case Status::Connectivity: return "connectivity";
    case Status::Busy: return "busy";
    case Status::Invalid: return "invalid";
    case Status::NotOwner: return "not_owner";
    case Status::NoIntent: return "no_intent";
  }
  return "invalid";
}
inline const char* name(Outcome s) {
  switch(s) {
    case Outcome::Written: return "written";
    case Outcome::Superseded: return "superseded";
    case Outcome::Cancelled: return "cancelled";
    case Outcome::Expired: return "expired";
  }
  return "cancelled";
}
struct Result {
  Status status;
  uint8_t opcode;
  uint32_t ticket;
  uint8_t replaced;
  bool accepted() const { return status==Status::Accepted || status==Status::Connectivity; }
};
struct Frame {
  Kind kind = Kind::Invalid;
  uint8_t opcode = 0, len = 0;
  char bytes[MaxPayload+1] = {};
  uint32_t at = 0, ticket = 0, generation = 0;
  bool assign(Kind type,uint8_t op,const char* data,size_t n) {
    if (!data || !n || n>MaxPayload) return false;
    kind=type; opcode=op; len=uint8_t(n);
    memcpy(bytes,data,n); bytes[n]=0;
    return true;
  }
};
struct Notice {
  uint32_t ticket = 0, generation = 0;
  uint8_t opcode = 0;
  Outcome outcome = Outcome::Cancelled;
};
struct Metrics {
  uint32_t accepted=0, busy=0, invalid=0, not_owner=0, no_intent=0;
  uint32_t written=0, superseded=0, cancelled=0, expired=0;
  uint32_t stop_requests=0, stop_written=0, notices_dropped=0, writer_waits=0;
  uint32_t last_written_ticket=0;
  uint8_t pending=0, high_water=0;
  bool stop_pending=false, intent=false, motion_written=false;
};

class State {
public:
  explicit State(const Frame& internalStopFrame) : internal_stop_(internalStopFrame) {
    internalStop();
  }
  // The transport admission gate serializes open/close before reusing a source.
  // A generation token is carried on outcomes, never assigned at send time.
  bool open(int source,uint32_t generation) {
    if (source==Nobody || owner_!=Nobody) return false;
    owner_=source; generation_=generation; return true;
  }
  void close(int source) {
    if (owner_!=source || source==Nobody) return;
    if (intent_ || motion_written_) revoke();
    else cancelPending();
    owner_=Nobody; generation_=0;
  }
  Result rejectInvalid(uint8_t n=0) { return reject(Status::Invalid,n); }

  Result submit(Frame f,int source,uint32_t now) {
    age(now);
    if (owner_!=source || source==Nobody) return reject(Status::NotOwner,f.opcode);
    if (f.kind==Kind::Connectivity) return {Status::Connectivity,f.opcode,0,0};
    if (f.kind==Kind::Invalid || f.len==0 || f.len>MaxPayload) return reject(Status::Invalid,f.opcode);
    if (f.kind==Kind::Stop) {
      // Cancel ALL earlier ordinary state. Only new explicit input may follow
      // this barrier. It is never blocked by a full ordinary queue.
      cancelPending();
      intent_=motion_written_=false;
      uint8_t replaced=0;
      if (stop_pending_ && stop_.ticket) { finish(stop_,Outcome::Superseded); replaced=1; }
      admit(f,now); stop_=f; stop_pending_=true; ++m_.stop_requests;
      water();
      return {Status::Accepted,f.opcode,f.ticket,replaced};
    }
    if (f.kind==Kind::Keepalive) {
      if (!intent_) return reject(Status::NoIntent,f.opcode);
      uint8_t replaced=0;
      if (keep_pending_) { finish(keep_,Outcome::Superseded); replaced=1; }
      admit(f,now); keep_=f; keep_pending_=true; last_intent_=now;
      water();
      return {Status::Accepted,f.opcode,f.ticket,replaced};
    }
    // Latest absolute targets may replace older work; discrete commands
    // are barriers within the corresponding domain. Identical read-only
    // queries may coalesce, but different tagged queries retain ordering.
    uint8_t replaced=coalesce(f);
    if (count_==Capacity) return reject(Status::Busy,f.opcode);
    admit(f,now);
    queue_[count_++]=f;
    if (drive(f.kind)) { intent_=true; last_intent_=now; }
    water();
    return {Status::Accepted,f.opcode,f.ticket,replaced};
  }

  // At most one frame per tick. No networking or waiting for UART capacity
  // inside the state lock. Keepalive can never be sent before an actual move.
  template<class Writer>
  void tick(uint32_t now,Writer&& write) {
    age(now);
    if (stop_pending_) {
      if (write(stop_,true)) {
        ++m_.stop_written;
        if(stop_.ticket) finish(stop_,Outcome::Written);
        stop_pending_=false;
      } else ++m_.writer_waits;
      return;
    }
    // A changed drive target must precede any lease renewal. Otherwise a
    // short heartbeat could keep an older target in effect while the larger
    // new drive frame is still waiting for UART capacity.
    for(uint8_t i=0;i<count_;++i) if(drive(queue_[i].kind)) {
      if(write(queue_[i],false)) {
        motion_written_=true;
        finish(queue_[i],Outcome::Written);erase(i);
        // Handoff of a motion command itself arms the UNO's lease, so an
        // earlier waiting heartbeat is redundant (and counted explicitly).
        if(keep_pending_){finish(keep_,Outcome::Superseded);keep_pending_=false;}
      }else ++m_.writer_waits;
      return;
    }
    if(intent_&&motion_written_&&keep_pending_) {
      if(write(keep_,false)){finish(keep_,Outcome::Written);keep_pending_=false;}
      else ++m_.writer_waits;
      return;
    }
    if(!count_)return;
    uint8_t index=0;
    // Keep camera absolute/relative and other actuator commands ordered.
    // Read-only telemetry never delays a pending control target.
    for(uint8_t i=0;i<count_;++i)if(queue_[i].kind!=Kind::Query){index=i;break;}
    if(write(queue_[index],false)){finish(queue_[index],Outcome::Written);erase(index);}
    else ++m_.writer_waits;
  }

  // Bounded generation-tagged exceptional outcomes for the network worker.
  // Normal UART handoff is accounted in metrics; UNO replies are unchanged.
  bool notice(Notice& out) {
    if(!notice_count_)return false;
    out=notices_[notice_head_];notice_head_=(notice_head_+1)%NoticeCapacity;--notice_count_;
    return true;
  }
  Metrics metrics() const {
    Metrics s=m_;
    s.pending=pending();s.stop_pending=stop_pending_;
    s.intent=intent_;s.motion_written=motion_written_;
    return s;
  }

private:
  static bool drive(Kind k){return k==Kind::DriveLatest||k==Kind::DriveDiscrete;}
  static bool absoluteCamera(Kind k){return k==Kind::Pan||k==Kind::Tilt||k==Kind::Both;}
  uint8_t pending() const {
    return count_+uint8_t(keep_pending_)+uint8_t(stop_pending_&&stop_.ticket);
  }
  void water(){if(pending()>m_.high_water)m_.high_water=pending();}
  Result reject(Status s,uint8_t n) {
    switch(s) {
      case Status::Busy: ++m_.busy;break;
      case Status::NotOwner: ++m_.not_owner;break;
      case Status::NoIntent: ++m_.no_intent;break;
      default:++m_.invalid;break;
    }
    return {s,n,0,0};
  }
  void admit(Frame& f,uint32_t now) {
    if(++next_ticket_==0)++next_ticket_;
    f.ticket=next_ticket_;f.at=now;f.generation=generation_;++m_.accepted;
  }
  void finish(const Frame& f,Outcome result) {
    switch(result) {
      case Outcome::Written: ++m_.written;m_.last_written_ticket=f.ticket;return;
      case Outcome::Superseded: ++m_.superseded;return;
      case Outcome::Cancelled: ++m_.cancelled;break;
      case Outcome::Expired: ++m_.expired;break;
    }
    if(!f.generation)return; // stock transport has no extra status protocol
    if(notice_count_==NoticeCapacity){++m_.notices_dropped;return;}
    uint8_t tail=(notice_head_+notice_count_)%NoticeCapacity;
    notices_[tail]={f.ticket,f.generation,f.opcode,result};++notice_count_;
  }
  void erase(uint8_t i) {
    for(uint8_t j=i+1;j<count_;++j)queue_[j-1]=queue_[j];
    --count_;
  }
  uint8_t coalesce(const Frame& f) {
    uint8_t n=0;
    for(int i=int(count_)-1;i>=0;--i) {
      const auto& old=queue_[i];
      bool replace=false;
      if(f.kind==Kind::DriveLatest) {
        if(old.kind==Kind::DriveDiscrete)break;
        replace=old.kind==Kind::DriveLatest;
      } else if(absoluteCamera(f.kind)) {
        if(old.kind==Kind::CameraRelative ||
           (old.kind==Kind::Both && f.kind!=Kind::Both))break;
        replace=absoluteCamera(old.kind)&&(f.kind==Kind::Both||f.kind==old.kind);
      } else if(f.kind==Kind::Query) {
        replace=old.kind==Kind::Query&&old.len==f.len&&!memcmp(old.bytes,f.bytes,f.len);
      } else break;
      if(replace){finish(old,Outcome::Superseded);erase(uint8_t(i));++n;}
    }
    return n;
  }
  void cancelPending() {
    for(uint8_t i=0;i<count_;++i)finish(queue_[i],Outcome::Cancelled);
    count_=0;
    if(keep_pending_){finish(keep_,Outcome::Cancelled);keep_pending_=false;}
  }
  void internalStop() {
    if(stop_pending_)return;
    // Codec supplies the internal STOP frame at construction.
    stop_=internal_stop_;
    stop_pending_=true;++m_.stop_requests;
  }
  void revoke() {
    cancelPending();intent_=motion_written_=false;internalStop();
  }
  void age(uint32_t now) {
    bool staleDrive=false;
    for(uint8_t i=0;i<count_;) {
      const Frame& f=queue_[i];
      if(uint32_t(now-f.at)<PendingMs){++i;continue;}
      staleDrive|=drive(f.kind);
      finish(f,Outcome::Expired);erase(i);
    }
    if(keep_pending_&&uint32_t(now-keep_.at)>=PendingMs) {
      finish(keep_,Outcome::Expired);keep_pending_=false;staleDrive=true;
    }
    if(staleDrive||(intent_&&uint32_t(now-last_intent_)>=LeaseMs))revoke();
  }
  Frame internal_stop_;
  Frame queue_[Capacity], keep_, stop_;
  uint8_t count_=0, notice_head_=0, notice_count_=0;
  bool keep_pending_=false,stop_pending_=false,intent_=false,motion_written_=false;
  int owner_=Nobody;
  uint32_t generation_=0,last_intent_=0,next_ticket_=0;
  Notice notices_[NoticeCapacity];
  Metrics m_;
};
}
