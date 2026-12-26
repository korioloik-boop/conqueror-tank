#pragma once
#include "Arduino.h"
#include <array>
#include <memory>
struct IPAddress{
    std::array<unsigned,4> a;
    IPAddress(unsigned x,unsigned y,unsigned z,unsigned w):a{x,y,z,w}{}
    unsigned operator[](size_t i)const{return a[i];}
};
namespace mock {
struct Client {
    IPAddress ip{192,168,4,10};
    bool open=true;
    std::deque<char> rx;
    std::vector<std::string> tx;
    void feed(const char *s){while(*s)rx.push_back(*s++);}
};
inline std::deque<std::shared_ptr<Client>> pending;
inline unsigned stations=1;
}
class NetworkClient{
    std::shared_ptr<mock::Client> p;
public:
    NetworkClient()=default;
    explicit NetworkClient(std::shared_ptr<mock::Client> v):p(v){}
    explicit operator bool()const{return p&&p->open;}
    bool connected()const{return p&&p->open;}
    IPAddress remoteIP()const{return p?p->ip:IPAddress(0,0,0,0);}
    void stop(){if(p)p->open=false;}
    unsigned available()const{return p?unsigned(p->rx.size()):0;}
    char read(){char ch=p->rx.front();p->rx.pop_front();return ch;}
    void print(const String& s){if(p)p->tx.emplace_back(s.c_str());}
    void print(const char *s){if(p)p->tx.emplace_back(s);}
};
class NetworkServer{
public:
    NetworkServer(IPAddress,unsigned){}
    void begin(){}
    void setNoDelay(bool){}
    NetworkClient accept(){
        if(mock::pending.empty())return NetworkClient();
        auto p=mock::pending.front();mock::pending.pop_front();return NetworkClient(p);
    }
};
struct MockWiFi {unsigned softAPgetStationNum()const{return mock::stations;}};
inline MockWiFi WiFi;
