#include "codec.h"
#include <string.h>
#if CODEC == 1
// Production UNO uses the vendored 6.11.1 and mutable zero-copy input.
// Desktop slots are larger; enlarge only the desktop test's pool.
#define ARDUINOJSON_EMBEDDED_MODE 1
#include "../../ConquerorCar_Driver_20220311/ArduinoJson-v6.11.1.h"
#ifdef __AVR__
using Document = StaticJsonDocument<200>;
#else
using Document = StaticJsonDocument<400>;
#endif

static size_t emit_reading(const Record& r, uint8_t* out) {
    // Existing legacy reading reply is plain tagged text, not JSON.
    char digits[5]; unsigned count=0; uint16_t v=r.value;
    do { digits[count++]=char('0'+v%10); v/=10; } while(v);
    size_t i=0; out[i++]='{';out[i++]=r.tag;out[i++]='_';
    while(count)out[i++]=digits[--count];
    out[i++]='}';out[i]=0;return i;
}
static bool parse_reading(uint8_t* p,size_t n,Record& r) {
    if(n<5 || n>9 || p[0]!='{' || p[2]!='_' || p[n-1]!='}')return false;
    r.tag=p[1]; uint32_t value=0;
    for(size_t i=3;i<n-1;++i){
        if(p[i]<'0'||p[i]>'9')return false;
        value=value*10+(p[i]-'0');
    }
    if(value>65535)return false;
    r.value=uint16_t(value);return true;
}
__attribute__((noinline)) size_t encode(Shape s,const Record& r,uint8_t* out) {
    if(s==READING)return emit_reading(r,out);
    Document doc; char tag[2]={char(r.tag),0};
    doc["H"]=tag;doc["N"]=r.kind;
    if(s>=SCALAR)doc["D1"]=r.a;
    if(s>=PAIR)doc["D2"]=r.b;
    if(s>=QUAD){doc["D3"]=r.c;doc["D4"]=r.d;}
    if(s==TIMED)doc["T"]=r.duration;
    return serializeJson(doc,reinterpret_cast<char*>(out),capacity);
}
__attribute__((noinline)) bool decode(Shape s,uint8_t* p,size_t n,Record& r) {
    if(s==READING)return parse_reading(p,n,r);
    if(!n || n>=capacity)return false;
    p[n]=0;Document doc;
    if(deserializeJson(doc,reinterpret_cast<char*>(p)))return false;
    const char* tag=doc["H"]; if(!tag || !tag[0] || tag[1])return false;
    r.tag=uint8_t(tag[0]);r.kind=doc["N"].as<uint8_t>();
    if(s>=SCALAR)r.a=doc["D1"].as<uint8_t>();
    if(s>=PAIR)r.b=doc["D2"].as<int16_t>();
    if(s>=QUAD){r.c=doc["D3"].as<uint8_t>();r.d=doc["D4"].as<uint8_t>();}
    if(s==TIMED)r.duration=doc["T"].as<uint32_t>();
    return true;
}
#elif CODEC == 2
#include "generated/records_bp.h"
__attribute__((noinline)) size_t encode(Shape s,const Record& r,uint8_t* out) {
    // Bitproto optimized encoders bit-copy into the destination.
    switch(s) {
        case HEADER:{Header x{r.tag,r.kind};EncodeHeader(&x,out);return BYTES_LENGTH_HEADER;}
        case SCALAR:{Scalar x{r.tag,r.kind,r.a};EncodeScalar(&x,out);return BYTES_LENGTH_SCALAR;}
        case PAIR:{Pair x{r.tag,r.kind,r.a,r.b};EncodePair(&x,out);return BYTES_LENGTH_PAIR;}
        case QUAD:{Quad x{r.tag,r.kind,r.a,uint8_t(r.b),r.c,r.d};EncodeQuad(&x,out);return BYTES_LENGTH_QUAD;}
        case TIMED:{Timed x{r.tag,r.kind,r.a,uint8_t(r.b),r.c,r.d,r.duration};EncodeTimed(&x,out);return BYTES_LENGTH_TIMED;}
        case READING:{Reading x{r.tag,r.value};EncodeReading(&x,out);return BYTES_LENGTH_READING;}
        default:return 0;
    }
}
__attribute__((noinline)) bool decode(Shape s,uint8_t* p,size_t n,Record& r) {
    switch(s) {
        case HEADER:{if(n!=BYTES_LENGTH_HEADER)return false;Header x{};DecodeHeader(&x,p);r.tag=x.tag;r.kind=x.kind;return true;}
        case SCALAR:{if(n!=BYTES_LENGTH_SCALAR)return false;Scalar x{};DecodeScalar(&x,p);r.tag=x.tag;r.kind=x.kind;r.a=x.a;return true;}
        case PAIR:{if(n!=BYTES_LENGTH_PAIR)return false;Pair x{};DecodePair(&x,p);r.tag=x.tag;r.kind=x.kind;r.a=x.a;r.b=x.b;return true;}
        case QUAD:{if(n!=BYTES_LENGTH_QUAD)return false;Quad x{};DecodeQuad(&x,p);r.tag=x.tag;r.kind=x.kind;r.a=x.a;r.b=x.b;r.c=x.c;r.d=x.d;return true;}
        case TIMED:{if(n!=BYTES_LENGTH_TIMED)return false;Timed x{};DecodeTimed(&x,p);r.tag=x.tag;r.kind=x.kind;r.a=x.a;r.b=x.b;r.c=x.c;r.d=x.d;r.duration=x.duration;return true;}
        case READING:{if(n!=BYTES_LENGTH_READING)return false;Reading x{};DecodeReading(&x,p);r.tag=x.tag;r.value=x.value;return true;}
        default:return false;
    }
}
#elif CODEC == 3
// Deliberately byte aligned; explicit shifts avoid native struct layout/padding.
static uint16_t u16(const uint8_t* p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
static void put16(uint8_t* p,uint16_t v){p[0]=uint8_t(v);p[1]=uint8_t(v>>8);}
__attribute__((noinline)) size_t encode(Shape s,const Record& r,uint8_t* p) {
    p[0]=r.tag;
    if(s==READING){put16(p+1,r.value);return 3;}
    p[1]=r.kind;if(s==HEADER)return 2;
    p[2]=r.a;if(s==SCALAR)return 3;
    if(s==PAIR){put16(p+3,uint16_t(r.b));return 5;}
    p[3]=uint8_t(r.b);p[4]=r.c;p[5]=r.d;
    if(s==QUAD)return 6;
    if(s!=TIMED)return 0;
    p[6]=uint8_t(r.duration);p[7]=uint8_t(r.duration>>8);
    p[8]=uint8_t(r.duration>>16);p[9]=uint8_t(r.duration>>24);
    return 10;
}
__attribute__((noinline)) bool decode(Shape s,uint8_t* p,size_t n,Record& r) {
    static constexpr uint8_t sizes[]={2,3,5,6,10,3};
    if(s>=SHAPE_COUNT || n!=sizes[s])return false;
    r.tag=p[0];if(s==READING){r.value=u16(p+1);return true;}
    r.kind=p[1];if(s>=SCALAR)r.a=p[2];
    if(s==PAIR)r.b=int16_t(u16(p+3));
    if(s>=QUAD){r.b=p[3];r.c=p[4];r.d=p[5];}
    if(s==TIMED)r.duration=uint32_t(p[6]) | (uint32_t(p[7])<<8) |
                            (uint32_t(p[8])<<16) | (uint32_t(p[9])<<24);
    return true;
}
#else
#error Benchmark codec selection must be 1..3
#endif
