#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "camera_intent_wire.h"

// Bounded policy, not a wire codec. uno_link.h classifies the supported
// commands and supplies the bytes; Writer accepts a complete frame without
// waiting for capacity.
namespace command_dispatch {
constexpr size_t MaxPayload = 95;
constexpr uint8_t Capacity = 8;
constexpr uint8_t NoticeCapacity = 16;
constexpr uint32_t PendingMs = 500;
constexpr uint32_t LeaseMs = 1600;
// N122 is what an operator holds right now, renewed every 150 ms. Losing the
// link must end it sooner than an autonomous or legacy timed command.
constexpr uint32_t ManualLeaseMs = 700;
// A drive target the UNO did not confirm is sent again; a release or STOP,
// which has no useful confirmation, is simply sent three times.
constexpr uint32_t ConfirmMs = 100, RepeatMs = 40;
constexpr uint8_t MaxResends = 5, StopRepeats = 2;
constexpr uint32_t CameraPendingMs = 300;
constexpr int Nobody = -1;

enum class Kind : uint8_t {
  Invalid, Connectivity, Stop, DriveLatest, DriveDiscrete, Keepalive,
  Pan, Tilt, Both, CameraRelative, CameraLatest, CameraNeutral, DriveNeutral, Light, Query
};
enum class Status : uint8_t { Accepted, Connectivity, Busy, Invalid, NotOwner, NoIntent, UnoFirmware };
enum class Outcome : uint8_t { Written, Superseded, Cancelled, Expired };
inline const char* name(Status s) {
  switch(s) {
    case Status::Accepted: return "accepted";
    case Status::Connectivity: return "connectivity";
    case Status::Busy: return "busy";
    case Status::Invalid: return "invalid";
    case Status::NotOwner: return "not_owner";
    case Status::NoIntent: return "no_intent";
    case Status::UnoFirmware: return "uno_firmware";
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
  uint8_t confirm = 0; // id in the UNO's OK reply, 0 if the target has none
  char bytes[MaxPayload+1] = {};
  uint32_t at = 0, ticket = 0, generation = 0;
  bool assign(Kind type,uint8_t op,const char* data,size_t n) {
    if (!data || !n || n>MaxPayload) return false;
    kind=type; opcode=op; len=uint8_t(n);
    memcpy(bytes,data,n); bytes[n]=0;
    return true;
  }
};
// Text release frames of the former JSON link, for host-diagnostic callers of
// the single-argument constructor only. The firmware passes binary ones.
constexpr char DriveNeutralBytes[]="{\"N\":122,\"D1\":0,\"D2\":0}";
constexpr char CameraNeutralBytes[]="{\"N\":123,\"D1\":0,\"D2\":0}";
inline Frame driveNeutralFrame() {
  Frame f;f.assign(Kind::DriveNeutral,122,DriveNeutralBytes,sizeof(DriveNeutralBytes)-1);return f;
}
inline Frame cameraNeutralFrame() {
  Frame f;f.assign(Kind::CameraNeutral,123,CameraNeutralBytes,sizeof(CameraNeutralBytes)-1);return f;
}
struct Notice {
  uint32_t ticket = 0, generation = 0;
  uint8_t opcode = 0;
  Outcome outcome = Outcome::Cancelled;
};
struct Metrics {
  uint32_t accepted=0, busy=0, invalid=0, not_owner=0, no_intent=0, uno_firmware=0;
  uint32_t written=0, superseded=0, cancelled=0, expired=0;
  uint32_t stop_requests=0, stop_written=0, notices_dropped=0, writer_waits=0;
  uint32_t last_written_ticket=0, resent=0;
  uint8_t pending=0, high_water=0;
  bool stop_pending=false, intent=false, motion_written=false;
  bool camera_intent=false, camera_written=false;
};

class State {
public:
  explicit State(const Frame& internalStopFrame) :
    State(internalStopFrame,driveNeutralFrame(),cameraNeutralFrame()) {}
  State(const Frame& internalStopFrame,const Frame& driveNeutralFrame,const Frame& cameraNeutralFrame) :
    internal_stop_(internalStopFrame),internal_drive_neutral_(driveNeutralFrame),
    internal_camera_neutral_(cameraNeutralFrame) {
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
    if (intent_ || motion_written_ || camera_intent_ || camera_written_ ||
        drive_neutral_pending_ || camera_neutral_pending_) revoke();
    else cancelPending();
    owner_=Nobody; generation_=0;
  }
  Result rejectInvalid(uint8_t n=0) { return reject(Status::Invalid,n); }

  // stopOnly: the UNO runs a firmware that understands nothing but STOP. Say
  // so for each command instead of accepting it and leaving it unanswered.
  // Releases are still accepted, so a cockpit has no reason to drop the link.
  Result submit(Frame f,int source,uint32_t now,bool stopOnly=false) {
    age(now);
    if (owner_!=source || source==Nobody) return reject(Status::NotOwner,f.opcode);
    if (f.kind==Kind::Connectivity) return {Status::Connectivity,f.opcode,0,0};
    if (f.kind==Kind::Invalid || f.len==0 || f.len>MaxPayload) return reject(Status::Invalid,f.opcode);
    if (f.kind==Kind::Stop) {
      // Cancel ALL earlier ordinary state. Only new explicit input may follow
      // this barrier. It is never blocked by a full ordinary queue.
      cancelPending();
      intent_=motion_written_=camera_intent_=camera_written_=false;
      uint8_t replaced=0;
      if (stop_pending_ && stop_.ticket) { finish(stop_,Outcome::Superseded); replaced=1; }
      admit(f,now); stop_=f; stop_pending_=true; ++m_.stop_requests;
      water();
      return {Status::Accepted,f.opcode,f.ticket,replaced};
    }
    if (f.kind==Kind::DriveNeutral) {
      cancelDrivePending(); intent_=false;
      return admitNeutral(f,now,drive_neutral_,drive_neutral_pending_);
    }
    if (f.kind==Kind::CameraNeutral) {
      cancelCameraDirectionPending(); camera_intent_=false;
      return admitNeutral(f,now,camera_neutral_,camera_neutral_pending_);
    }
    if (stopOnly) return reject(Status::UnoFirmware,f.opcode);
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
    // A repeated release must not end what the operator starts after it. A
    // repeated STOP also ends camera moves, lights and modes.
    if (drive(f.kind) || (repeat_.kind==Kind::Stop && f.kind!=Kind::Query)) repeats_=0;
    queue_[count_++]=f;
    if (drive(f.kind)) { intent_=true; last_intent_=now; arcade_drive_=f.opcode==122; }
    if (f.kind==Kind::CameraLatest) { camera_intent_=true; last_camera_=now; }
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
        repeat(stop_,now);
        ++m_.stop_written;
        if(stop_.ticket) finish(stop_,Outcome::Written);
        stop_pending_=false;
      } else ++m_.writer_waits;
      return;
    }
    // Domain-specific release barriers cannot be blocked by ordinary work or
    // cancel unrelated explicit motor/camera input. Global STOP remains first.
    if(drive_neutral_pending_) {
      if(writeNeutral(drive_neutral_,drive_neutral_pending_,write)) {
        motion_written_=false;repeat(drive_neutral_,now);
      }
      return;
    }
    if(camera_neutral_pending_) {
      if(writeNeutral(camera_neutral_,camera_neutral_pending_,write))camera_written_=false;
      return;
    }
    if(repeats_&&uint32_t(now-repeat_at_)>=RepeatMs) {
      if(write(repeat_,true)){--repeats_;repeat_at_=now;++m_.resent;}
      else ++m_.writer_waits;
      return;
    }
    // A changed drive target must precede any lease renewal. Otherwise a
    // short heartbeat could keep an older target in effect while the larger
    // new drive frame is still waiting for UART capacity.
    for(uint8_t i=0;i<count_;++i) if(drive(queue_[i].kind)) {
      if(write(queue_[i],false)) {
        motion_written_=true;
        unconfirmed_=queue_[i];resends_=0;confirm_at_=now;
        finish(queue_[i],Outcome::Written);erase(i);
        // Handoff of a motion command itself arms the UNO's lease, so an
        // earlier waiting heartbeat is redundant (and counted explicitly).
        if(keep_pending_){finish(keep_,Outcome::Superseded);keep_pending_=false;}
      }else ++m_.writer_waits;
      return;
    }
    // Without this, one damaged frame would leave the previous target in
    // effect for as long as the operator holds the new one.
    if(intent_&&motion_written_&&unconfirmed_.confirm&&resends_<MaxResends&&
       uint32_t(now-confirm_at_)>=ConfirmMs) {
      if(write(unconfirmed_,false)){++resends_;confirm_at_=now;++m_.resent;}
      else ++m_.writer_waits;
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
    if(write(queue_[index],false)){
      const Kind kind=queue_[index].kind;
      if(kind==Kind::CameraLatest)camera_written_=true;
      else if(camera(kind))camera_intent_=camera_written_=false;
      finish(queue_[index],Outcome::Written);erase(index);
      // A direction queued behind that finite move keeps its own lease.
      if(camera(kind))for(uint8_t i=0;i<count_;++i)
        if(queue_[i].kind==Kind::CameraLatest)camera_intent_=true;
    }
    else ++m_.writer_waits;
  }

  // The UNO executed the target with this id.
  void confirmed(uint8_t id) {
    if(id&&id==unconfirmed_.confirm)unconfirmed_.confirm=0;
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
    s.pending=pending();s.stop_pending=stop_pending_||drive_neutral_pending_||camera_neutral_pending_;
    s.intent=intent_;s.motion_written=motion_written_;
    s.camera_intent=camera_intent_;s.camera_written=camera_written_;
    return s;
  }

private:
  static bool drive(Kind k){return k==Kind::DriveLatest||k==Kind::DriveDiscrete;}
  static bool absoluteCamera(Kind k){return k==Kind::Pan||k==Kind::Tilt||k==Kind::Both;}
  static bool camera(Kind k){return absoluteCamera(k)||k==Kind::CameraRelative||k==Kind::CameraLatest;}
  uint8_t pending() const {
    return count_+uint8_t(keep_pending_)+uint8_t(stop_pending_&&stop_.ticket)+
      uint8_t(drive_neutral_pending_&&drive_neutral_.ticket)+uint8_t(camera_neutral_pending_&&camera_neutral_.ticket);
  }
  Result admitNeutral(Frame f,uint32_t now,Frame& slot,bool& pendingFlag) {
    uint8_t replaced=0;
    if(pendingFlag&&slot.ticket){finish(slot,Outcome::Superseded);replaced=1;}
    admit(f,now);slot=f;pendingFlag=true;++m_.stop_requests;water();
    return {Status::Accepted,f.opcode,f.ticket,replaced};
  }
  template<class Writer>
  bool writeNeutral(Frame& slot,bool& pendingFlag,Writer& write) {
    if(!write(slot,true)){++m_.writer_waits;return false;}
    ++m_.stop_written;if(slot.ticket)finish(slot,Outcome::Written);pendingFlag=false;return true;
  }
  void repeat(const Frame& f,uint32_t now) {
    repeat_=f;repeat_at_=now;
    repeats_=f.opcode==110?0:StopRepeats; // N110 has its own tagged reply
    unconfirmed_.confirm=0;
  }
  void water(){if(pending()>m_.high_water)m_.high_water=pending();}
  Result reject(Status s,uint8_t n) {
    switch(s) {
      case Status::Busy: ++m_.busy;break;
      case Status::NotOwner: ++m_.not_owner;break;
      case Status::NoIntent: ++m_.no_intent;break;
      case Status::UnoFirmware: ++m_.uno_firmware;break;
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
      } else if(f.kind==Kind::CameraLatest) {
        // Replace only an older direction. A pending N5/N106 is still written
        // first: this direction may leave one of its axes alone (Center + pan).
        replace=old.kind==Kind::CameraLatest;
      } else if(absoluteCamera(f.kind)) {
        if(old.kind==Kind::CameraLatest)replace=true;
        else if(old.kind==Kind::CameraRelative ||
           (old.kind==Kind::Both && f.kind!=Kind::Both))break;
        else replace=absoluteCamera(old.kind)&&(f.kind==Kind::Both||f.kind==old.kind);
      } else if(f.kind==Kind::CameraRelative) {
        replace=old.kind==Kind::CameraLatest;
      } else if(f.kind==Kind::Query) {
        replace=old.kind==Kind::Query&&old.len==f.len&&!memcmp(old.bytes,f.bytes,f.len);
      } else break;
      if(replace){finish(old,Outcome::Superseded);erase(uint8_t(i));++n;}
    }
    return n;
  }
  void cancelDrivePending() {
    for(uint8_t i=0;i<count_;) {
      if(!drive(queue_[i].kind)){++i;continue;}
      finish(queue_[i],Outcome::Cancelled);erase(i);
    }
    if(keep_pending_){finish(keep_,Outcome::Cancelled);keep_pending_=false;}
    unconfirmed_.confirm=0;
  }
  void cancelCameraDirectionPending() {
    // A hold/expired directional lease must not erase a fresh, finite
    // explicit N5 or N106 already accepted in the same camera domain.
    for(uint8_t i=0;i<count_;) {
      if(queue_[i].kind!=Kind::CameraLatest){++i;continue;}
      finish(queue_[i],Outcome::Cancelled);erase(i);
    }
  }
  void cancelPending() {
    for(uint8_t i=0;i<count_;++i)finish(queue_[i],Outcome::Cancelled);
    count_=0;unconfirmed_.confirm=0;
    if(keep_pending_){finish(keep_,Outcome::Cancelled);keep_pending_=false;}
    if(drive_neutral_pending_&&drive_neutral_.ticket)finish(drive_neutral_,Outcome::Cancelled);
    if(camera_neutral_pending_&&camera_neutral_.ticket)finish(camera_neutral_,Outcome::Cancelled);
    drive_neutral_pending_=camera_neutral_pending_=false;
  }
  void internalStop() {
    if(stop_pending_)return;
    // Codec supplies the internal STOP frame at construction.
    stop_=internal_stop_;
    stop_pending_=true;++m_.stop_requests;
  }
  void revoke() {
    cancelPending();intent_=motion_written_=camera_intent_=camera_written_=false;internalStop();
  }
  void revokeDrive() {
    cancelDrivePending();intent_=false;
    if(!drive_neutral_pending_){drive_neutral_=internal_drive_neutral_;drive_neutral_pending_=true;++m_.stop_requests;}
  }
  void revokeCamera() {
    cancelCameraDirectionPending();camera_intent_=false;
    if(!camera_neutral_pending_){camera_neutral_=internal_camera_neutral_;camera_neutral_pending_=true;++m_.stop_requests;}
  }
  void age(uint32_t now) {
    bool staleDrive=false,staleCamera=false;
    for(uint8_t i=0;i<count_;) {
      const Frame& f=queue_[i];
      const uint32_t useful=f.kind==Kind::CameraLatest?CameraPendingMs:PendingMs;
      if(uint32_t(now-f.at)<useful){++i;continue;}
      staleDrive|=drive(f.kind);staleCamera|=f.kind==Kind::CameraLatest;
      finish(f,Outcome::Expired);erase(i);
    }
    if(keep_pending_&&uint32_t(now-keep_.at)>=PendingMs) {
      finish(keep_,Outcome::Expired);keep_pending_=false;staleDrive=true;
    }
    if(staleDrive||(intent_&&uint32_t(now-last_intent_)>=(arcade_drive_?ManualLeaseMs:LeaseMs))) {
      // N122 is the independent manual stream. Preserve historical global
      // STOP semantics for legacy drive modes and all connection revocation.
      if(arcade_drive_)revokeDrive();else {revoke();return;}
    }
    if(staleCamera||(camera_intent_&&uint32_t(now-last_camera_)>=camera_intent_wire::LeaseMs))revokeCamera();
  }
  Frame internal_stop_,internal_drive_neutral_,internal_camera_neutral_;
  Frame queue_[Capacity], keep_, stop_, drive_neutral_, camera_neutral_;
  uint8_t count_=0, notice_head_=0, notice_count_=0;
  bool keep_pending_=false,stop_pending_=false,intent_=false,motion_written_=false;
  bool drive_neutral_pending_=false,camera_neutral_pending_=false,arcade_drive_=false;
  bool camera_intent_=false,camera_written_=false;
  Frame unconfirmed_, repeat_;
  uint8_t resends_=0,repeats_=0;
  uint32_t confirm_at_=0,repeat_at_=0;
  int owner_=Nobody;
  uint32_t generation_=0,last_intent_=0,last_camera_=0,next_ticket_=0;
  Notice notices_[NoticeCapacity];
  Metrics m_;
};
}
