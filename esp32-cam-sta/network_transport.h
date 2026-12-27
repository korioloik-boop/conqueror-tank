#pragma once
#include "network_outbox.h"

namespace network_transport {
using network_outbox::Channel;
using network_outbox::Message;
using network_outbox::Outcome;
using network_outbox::Snapshot;
void start();
void opened(uint32_t generation,Channel channel);
void closed(uint32_t generation);
uint32_t generation();
void publish(const char* bytes,size_t len);
void publishFor(uint32_t generation,const char* bytes,size_t len);
bool publishStatus(uint32_t generation,const char* bytes,size_t len);
void recordRx(uint32_t generation);
void recordCommand(uint32_t generation,bool accepted);
Snapshot snapshot();
uint32_t webCloseRequested();
uint32_t reserveWebJob();
void postingFailed(uint32_t generation);
bool takeWeb(uint32_t generation,Message& m);
void finishWebJob(uint32_t generation);
void completed(Outcome outcome);
Outcome sendOnce(int fd,const void* bytes,size_t len,int flags=0);
}
