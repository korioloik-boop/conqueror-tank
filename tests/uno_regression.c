// Production ELF integration: virtual ATmega328P registers/UART, no hardware.
// Heap accounting uses AVR-libc allocator symbols/layout. All measurements are
// sampled observations, not proof of worst-case SRAM safety.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <simavr/sim_io.h>
#include <simavr/avr_ioport.h>
#include <simavr/avr_uart.h>
#include <simavr/sim_cycle_timers.h>

static avr_t *a;
static avr_irq_t *uart_in, *echo_pin;
static unsigned heap_start, brk_addr, free_addr, heap_end_addr, prologue_pc, epilogue_pc;
static unsigned max_stack, max_extent, min_gap=UINT_MAX, min_gap_pc;
static unsigned max_idle_holes,max_idle_free,min_largest_when_free=UINT_MAX;
static unsigned checks, xfails, frames, boot_lines, boot_count;
static unsigned echo_us, trig_prev, echo_triggers, echo_mode;
static char reply[4096]; static size_t reply_len;
static unsigned long long sample_at;
static int quiet, monitor=1;

#define RAMEND_UNO 0x8ff
#define CHECK(condition, label) do { \
    if(!(condition)){fprintf(stderr,"FAIL [%s] cycle=%llu STBY=%d response=%.*s\n",label,(unsigned long long)a->cycle,stby(),(int)reply_len,reply);exit(1);} \
    ++checks; if(!quiet)printf("PASS %s\n",label); \
} while(0)

static void setword(unsigned addr,unsigned v){a->data[addr]=v&255;a->data[addr+1]=v>>8;}
static unsigned word(unsigned addr){return (unsigned)a->data[addr] | ((unsigned)a->data[addr+1]<<8);}
static unsigned port(char name){
    avr_ioport_state_t p={.name=name};
    avr_ioctl(a,AVR_IOCTL_IOPORT_GETSTATE(name),&p);
    return p.port;
}
static int stby(void){return !!(port('D')&(1u<<3));}
static unsigned duty(unsigned pin){
    // D5=OC0B (OCR0B 0x48, COM0B1 bit5); D6=OC0A.
    unsigned bit=pin==5?5:7, reg=pin==5?0x48:0x47;
    return a->data[0x44]&(1u<<bit)?a->data[reg]:((port('D')&(1u<<pin))?255:0);
}
static unsigned brk(void){unsigned v=brk_addr?word(brk_addr):0;return v?v:heap_start;}
static void sample(void){
    if(!monitor||!heap_start)return;
    // Ignore instructions inside GCC shared prologue/epilogue, where a
    // partially updated SPL/SPH can be sampled. Bounds checked again at idle.
    unsigned pc=a->pc;
    if((prologue_pc && pc>=prologue_pc && pc<prologue_pc+0x40)||
       (epilogue_pc && pc>=epilogue_pc && pc<epilogue_pc+0x40))return;
    unsigned sp=word(0x5d), h=brk();
    if(sp>RAMEND_UNO||sp<0x100||h<heap_start||h>RAMEND_UNO+1)return;
    unsigned stack=RAMEND_UNO-sp, extent=h-heap_start;
    unsigned gap=sp>=h?sp-h+1:0;
    if(stack>max_stack)max_stack=stack;
    if(extent>max_extent)max_extent=extent;
    if(gap<min_gap){min_gap=gap;min_gap_pc=pc;}
}
static void run_us(unsigned usec){
    avr_cycle_count_t end=a->cycle+(avr_cycle_count_t)16*usec;
    while(a->cycle<end){
        int state=avr_run(a);
        if(state==cpu_Crashed||state==cpu_Done){fprintf(stderr,"CPU stopped: %d, SP=0x%x, heap=0x%x, sampled_min_gap=%u, pc=0x%x\n",state,word(0x5d),brk(),min_gap,a->pc);exit(1);}
        if(a->cycle>=sample_at){sample_at=a->cycle+64;sample();}
    }
}
static void run_ms(unsigned ms){while(ms>1000){run_us(1000000);ms-=1000;}run_us(ms*1000);}
static void uart_out(struct avr_irq_t *irq,uint32_t value,void *arg){
    (void)irq;(void)arg;
    char c=(char)(value&255);
    if(reply_len+1<sizeof(reply)){reply[reply_len++]=c;reply[reply_len]=0;}
    static const char marker[]="MPU6050_chip_id:";
    static unsigned seen;
    if(c==marker[seen]){
        if(++seen==sizeof(marker)-1){++boot_lines;seen=0;}
    }else seen=c==marker[0]?1:0;
}
static void clear_reply(void){reply_len=0;reply[0]=0;}
static void raw(const char *s,size_t n){
    for(size_t i=0;i<n;++i){avr_raise_irq(uart_in,(unsigned char)s[i]);run_us(2000);}
}
static void send_wait(const char *s,unsigned settle){
    clear_reply();raw(s,strlen(s));run_ms(settle);++frames;
}
static void send(const char *s){send_wait(s,70);}
static void expected(const char *s,const char *label){CHECK(strcmp(reply,s)==0,label);}
static void silent(const char *label){CHECK(reply_len==0,label);}
static void stop(void){send("{\"N\":100}");expected("{ok}","N100 acknowledgement");CHECK(!stby()&&!duty(5)&&!duty(6),"N100 STBY and PWM disabled");}
static void drive(void){send("{\"H\":\"t\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");expected("{t_ok}","N120 acknowledgement");CHECK(stby()&&duty(5)==180&&duty(6)==180,"N120 PWM both tracks");}
static void range(void){send_wait("{\"H\":\"r\",\"N\":21,\"D1\":2}",150);expected("{r_150}","no echo original telemetry value");}

typedef struct { unsigned extent,live,free_storage,holes,largest,gap; } heap_stats;
static heap_stats heap_read(void){
    // Read only after commands have settled, not inside malloc/free.
    // avr-libc freelist node = 16-bit sz (payload length), 16-bit next.
    heap_stats s={0};
    unsigned h=brk(), sp=word(0x5d), p=free_addr?word(free_addr):0, last_end=heap_start;
    CHECK(h>=heap_start && h<=RAMEND_UNO+1 && sp>=h && sp<=RAMEND_UNO,"heap bounds at idle");
    s.extent=h-heap_start; s.gap=sp-h+1;
    while(p){
        CHECK(p>=last_end && p>=heap_start && p+4<=h,"freelist address/order");
        unsigned sz=word(p), next=word(p+2);
        CHECK(sz>=2 && sz<=h-p-2,"freelist chunk bounds");
        last_end=p+2+sz; s.free_storage+=sz+2; ++s.holes;
        if(sz>s.largest)s.largest=sz;
        p=next;
        CHECK(s.holes<=s.extent/4+1,"freelist acyclic");
    }
    CHECK(s.free_storage<=s.extent,"free storage <= heap extent");
    s.live=s.extent-s.free_storage;
    if(s.holes>max_idle_holes)max_idle_holes=s.holes;
    if(s.free_storage>max_idle_free)max_idle_free=s.free_storage;
    if(s.holes&&s.largest<min_largest_when_free)min_largest_when_free=s.largest;
    return s;
}
static void heap_print(const char *name,heap_stats s){
    printf("HEAP %s extent=%u occupied=%u free_storage=%u holes=%u largest_free_payload=%u idle_gap=%u\n",
           name,s.extent,s.live,s.free_storage,s.holes,s.largest,s.gap);
}
static avr_cycle_count_t echo_low(struct avr_t *avr,avr_cycle_count_t when,void *p){
    (void)avr;(void)when;(void)p;avr_raise_irq(echo_pin,0);return 0;
}
static avr_cycle_count_t echo_high(struct avr_t *avr,avr_cycle_count_t when,void *p){
    (void)when;(void)p;avr_raise_irq(echo_pin,1);
    avr_cycle_timer_register_usec(avr,echo_us,echo_low,NULL);
    return 0;
}
static void trig(struct avr_irq_t *irq,uint32_t value,void *p){
    (void)irq;(void)p;
    unsigned now=value&1;
    if(trig_prev&&!now){
        ++echo_triggers;
        if(echo_mode==1)avr_cycle_timer_register_usec(a,200,echo_high,NULL);
    }
    trig_prev=now;
}
static void echo_set(unsigned mode,unsigned pulse){
    echo_mode=mode;echo_us=pulse;avr_raise_irq(echo_pin,mode==2?1:0);
    run_ms(230); // expire the production range cache
}

static void core_contract(void){
    CHECK(!stby(),"boot idle with absent MPU6050");
    drive();run_ms(850);send("{\"H\":\"t\",\"N\":121}");silent("N121 no acknowledgement");run_ms(900);CHECK(stby(),"pilot renewal");
    range();run_ms(1200);CHECK(!stby(),"telemetry not a renewal");
    send("{\"H\":\"t\",\"N\":121}");CHECK(!stby(),"expired renewal cannot restart");
    drive();stop();
    send("{ \"D4\" : 2, \"D3\": 254, \"N\":120, \"D2\":1, \"D1\":1, \"H\":\"order\" }");
    expected("{order_ok}","whitespace and reordered fields");
    CHECK(stby()&&duty(5)==1&&duty(6)==254&&(port('D')&128)&&!(port('B')&1),"PWM and direction boundaries");
    send("{\"N\":120,\"D1\":255,\"D2\":1,\"D3\":128,\"D4\":0}");
    expected("{t_ok}","missing H defaults to t");
    CHECK(stby()&&duty(5)==255&&duty(6)==0,"single track disabled direction=0");
    send("{\"H\":\"z\",\"N\":120,\"D1\":0,\"D2\":1,\"D3\":0,\"D4\":2}");
    silent("all-zero speed has no acknowledgement");CHECK(!stby(),"zero-speed stops");
    send("{\"H\":\"u\",\"N\":1,\"D1\":0,\"D2\":100,\"D3\":1}");
    expected("{u_ok}","legacy N1 reply");stop();
    send("{\"H\":\"u\",\"N\":3,\"D1\":3,\"D2\":100}");
    expected("{u_ok}","legacy N3 reply");stop();
    send("{\"H\":\"u\",\"N\":4,\"D1\":100,\"D2\":120}");
    expected("{u_ok}","legacy N4 reply");stop();
    send_wait("{\"H\":\"servo\",\"N\":5,\"D1\":1,\"D2\":90}",650);
    expected("{servo_ok}","servo response");CHECK(!stby(),"servo does not start motor");
    send("{\"H\":\"led\",\"N\":8,\"D1\":0,\"D2\":1,\"D3\":2,\"D4\":3}");expected("{led_ok}","RGB response");
    send_wait("{\"H\":\"timed\",\"N\":7,\"D1\":0,\"D2\":1,\"D3\":2,\"D4\":3,\"T\":20}",100);
    expected("{timed_ok}","all seven JSON fields and timed LED response");
    send("{\"H\":\"s\",\"N\":22,\"D1\":0}");CHECK(!strncmp(reply,"{s_",3)&&strchr(reply,'}'),"line sensor remains available");
    send("{\"H\":\"g\",\"N\":23}");CHECK(!strcmp(reply,"{g_true}")||!strcmp(reply,"{g_false}"),"ground sensor reply shape");
    send("{\"H\":\"l\",\"N\":105,\"D1\":1}");silent("brightness no reply");
    send("{\"H\":\"p\",\"N\":110}");expected("{p_ok}","program mode reply");CHECK(!stby(),"program mode stopped");
    send("{\"N\":102,\"D1\":9}");CHECK(!stby(),"rocker protocol stop retained");
}

static void sensor_faults(void){
    echo_set(0,0);range();
    echo_set(2,0);range(); // echo input stuck high
    echo_set(1,580);
    send("{\"H\":\"r\",\"N\":21,\"D1\":2}");
    unsigned distance=999; int n=sscanf(reply,"{r_%u}",&distance);
    CHECK(n==1 && distance>=3 && distance<=15,"short virtual echo in near range");
    unsigned before=echo_triggers;
    send("{\"H\":\"c\",\"N\":21,\"D1\":1}");expected("{c_true}","range boolean and cache");
    CHECK(echo_triggers==before,"cached range does not pulse trigger");
    echo_set(1,2320);
    send("{\"H\":\"r\",\"N\":21,\"D1\":2}"); n=sscanf(reply,"{r_%u}",&distance);
    CHECK(n==1&&distance>=23&&distance<=45,"longer virtual echo in far range");
    send("{\"H\":\"c\",\"N\":21,\"D1\":1}");expected("{c_false}","obstacle false at range > threshold");
    echo_set(0,0);range();
    // STOP arrives while a legacy blocking servo command is executing; no
    // real timing guarantee on hardware, but UART drains once command completes.
    drive();clear_reply();raw("{\"H\":\"s\",\"N\":5,\"D1\":1,\"D2\":90}",strlen("{\"H\":\"s\",\"N\":5,\"D1\":1,\"D2\":90}"));
    run_ms(30);raw("{\"N\":100}",9);run_ms(750);
    CHECK(strstr(reply,"{s_ok}")&&strstr(reply,"{ok}"),"STOP queued during servo gets acknowledged");
    CHECK(!stby()&&!duty(5)&&!duty(6),"STOP during servo takes effect");
}

static void make_range(char *buf,size_t cap,size_t length,char fill){
    const char prefix[]="{\"H\":\"",suffix[]="\",\"N\":21,\"D1\":2}";
    size_t overhead=strlen(prefix)+strlen(suffix);
    if(length<overhead||length+1>cap)abort();
    strcpy(buf,prefix);memset(buf+strlen(prefix),fill,length-overhead);
    strcpy(buf+length-strlen(suffix),suffix);
}
static void make_range_reply(char *buf,size_t cap,size_t length,char fill){
    const size_t overhead=strlen("{\"H\":\"\",\"N\":21,\"D1\":2}");
    if(length<overhead||length-overhead+7>=cap)abort();
    buf[0]='{';memset(buf+1,fill,length-overhead);strcpy(buf+1+length-overhead,"_150}");
}
static void serial_faults(void){
    stop();
    const char *invalid[]={
        "garbage } []\r\n","{","{bad}","{\"N\":}","{\"N\":999}","{}",
        "{\"H\":\"x\",\"N\":null}","{\"H\":\"x\",\"D1\":255}",
        "{\"N\":120,\"D1\":-1,\"D2\":1,\"D3\":180,\"D4\":1}",
        "{\"N\":120,\"D1\":256,\"D2\":1,\"D3\":180,\"D4\":1}",
        "{\"N\":120,\"D1\":120,\"D2\":3,\"D3\":120,\"D4\":1}",
        "{\"N\":101,\"D1\":99}","{\"N\":102,\"D1\":99}"
    };
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);++i){
        send(invalid[i]);silent("malformed/out-of-range idle frame no reply");CHECK(!stby(),"malformed/out-of-range idle frame no movement");
        range();
    }
    clear_reply();raw("{\"N\":120,\"D1\":180,",strlen("{\"N\":120,\"D1\":180,"));run_ms(300);
    silent("truncated motion has no reply");CHECK(!stby(),"truncated motion does not start");
    range(); // new { discards abandoned frame
    clear_reply();raw("{\"H\":\"a\",\"N\":21,",strlen("{\"H\":\"a\",\"N\":21,"));run_ms(100);
    raw("\"D1\":2}",strlen("\"D1\":2}"));run_ms(70);expected("{a_150}","fragmented valid frame across pause");
    clear_reply();raw("{\"H\":\"a\",\"N\":21,\"D1\":2}{\"H\":\"b\",\"N\":21,\"D1\":2}",strlen("{\"H\":\"a\",\"N\":21,\"D1\":2}{\"H\":\"b\",\"N\":21,\"D1\":2}"));
    run_ms(130);expected("{a_150}{b_150}","back-to-back concatenated JSON frames");
    char msg[160], want[160];make_range(msg,sizeof(msg),95,'a');make_range_reply(want,sizeof(want),95,'a');
    send_wait(msg,150);expected(want,"maximum accepted 95-byte frame");
    make_range(msg,sizeof(msg),96,'b');send(msg);silent("96-byte frame dropped");range();
    make_range(msg,sizeof(msg),150,'c');send(msg);silent("oversize frame dropped");range();
    const char nul[]={'{','"','N','"',':',0,'1','2','0','}'};
    clear_reply();raw(nul,sizeof(nul));run_ms(70);silent("embedded NUL invalid");range();
    drive();
    send("{\"N\":120,\"D1\":300,\"D2\":1,\"D3\":120,\"D4\":1}");silent("invalid N120 no ack");CHECK(!stby(),"invalid N120 revokes active drive");
    drive();run_ms(1100);send("{\"N\":121");silent("truncated renewal no reply");run_ms(1000);
    CHECK(!stby(),"truncated heartbeat cannot extend lease");range();
}

static uint32_t rng;
static uint32_t next_random(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static void fuzz(void){
    quiet=1; rng=0x5a17c9e3;
    char b[160];const char junk[]=" abcdefXYZ[],:!@#$%&()~?";
    for(unsigned i=0;i<120;++i){
        size_t n=3+next_random()%140;b[0]='{';
        for(size_t j=1;j<n-1;++j)b[j]=junk[next_random()%(sizeof(junk)-1)];
        b[n-1]=(i%3)?'}':' ';b[n]=0;
        send(b);CHECK(!stby()&&reply_len==0,"seeded malformed frame fail closed");
        send_wait("{\"H\":\"r\",\"N\":21,\"D1\":2}",150);
        if(strcmp(reply,"{r_150}"))fprintf(stderr,"fuzz sentinel failed at iteration=%u size=%zu payload=%s\n",i,n,b);
        expected("{r_150}","fuzz sentinel");
    }
    quiet=0;puts("PASS fuzz 120 deterministic malformed/truncated/oversize frames, each followed by valid sentinel");
}
static void known_legacy(void){
    // These are direct-UART defense-in-depth cases, not claims about the
    // normal ESP validator. Unsafe legacy behavior must remain visible.
    const char *cases[]={
        "{\"N\":120,\"D1\":180,\"D2\":1}", // missing B fields
        "{\"N\":\"120\",\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}", // type coercion
        "{\"outer\":{\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}}" // resets on inner {
    };
    const char *labels[]={"raw UART partial N120 accepted","raw UART numeric string N accepted","raw UART nested object resynchronizes to inner command"};
    for(unsigned i=0;i<sizeof(cases)/sizeof(*cases);++i){
        stop();send(cases[i]);
        if(stby()){printf("XFAIL %s (legacy known behavior: STBY asserted)\n",labels[i]);++xfails;stop();}
        else { fprintf(stderr,"XPASS %s: update/document the contract if fixed\n",labels[i]);exit(1); }
    }
}
static void stress_batch(unsigned count){
    // Identical deterministic mixed sequence after warmup. Tags vary from
    // one byte to the protocol's max, exercising allocator resizing/holes.
    rng=0xbadc0ffe;char msg[160],want[160],tag[72];
    for(unsigned i=0;i<count;++i){
        const unsigned k=next_random()%10, len=1+next_random()%50;
        memset(tag,'a'+i%26,len);tag[len]=0;
        if(k<=2){
            const size_t total=25+(next_random()%71);make_range(msg,sizeof(msg),total,'a'+i%26);
            make_range_reply(want,sizeof(want),total,'a'+i%26);
            send_wait(msg,220);expected(want,"stress variable tag/range reply");
        }else if(k==3){
            snprintf(msg,sizeof(msg),"{\"H\":\"%s\",\"N\":22,\"D1\":%u}",tag,i%3);
            send_wait(msg,200);snprintf(want,sizeof(want),"{%s_",tag);CHECK(!strncmp(reply,want,strlen(want))&&strchr(reply,'}'),"stress line reply");
        }else if(k==4){
            snprintf(msg,sizeof(msg),"{\"H\":\"%s\",\"N\":23}",tag);
            send_wait(msg,200);snprintf(want,sizeof(want),"{%s_",tag);CHECK(!strncmp(reply,want,strlen(want))&&strchr(reply,'}'),"stress ground reply");
        }else if(k==5){
            snprintf(msg,sizeof(msg),"{\"H\":\"%.40s\",\"N\":8,\"D1\":0,\"D2\":1,\"D3\":2,\"D4\":3}",tag);
            send_wait(msg,200);snprintf(want,sizeof(want),"{%.40s_ok}",tag);expected(want,"stress LED reply");
        }else if(k==6){
            drive();stop();
        }else if(k==7){
            send("{\"N\":121}");silent("stress idle renewal");CHECK(!stby(),"stress idle renewal cannot start");
        }else if(k==8){
            send("{bad}");silent("stress invalid JSON");range();
        }else{
            send_wait("{\"H\":\"s\",\"N\":5,\"D1\":1,\"D2\":90}",620);expected("{s_ok}","stress servo reply");
        }
        CHECK(!stby(),"stress returns stopped");
        (void)heap_read(); // per-command idle fragmentation, never inside malloc/free
    }
    // Same live roots at checkpoints: longest legal H retained intentionally
    // by global String. Force deterministic short command then quiet idle.
    stop();run_ms(150);
}
static void oom_contract(void){
    // Constrain the actual AVR-libc allocator in the simulated CPU. No
    // production hooks and no writes to real hardware. Restore afterward.
    if(!heap_end_addr)abort();
    drive();
    unsigned saved=word(heap_end_addr);
    setword(heap_end_addr,brk()+2);
    char msg[110],want[110];make_range(msg,sizeof(msg),95,'w');make_range_reply(want,sizeof(want),95,'w');
    send_wait(msg,220);
    if(strcmp(reply,want)){printf("XFAIL constrained heap loses correct long-tag response (%zu bytes)\n",reply_len);++xfails;}
    else {fprintf(stderr,"XPASS constrained heap long tag response; review expected fault\n");exit(1);}
    stop();
    setword(heap_end_addr,saved);
    send_wait(msg,220);expected(want,"full long tag response after restoring heap budget");
    range();
}
static void memory_stress(unsigned count,unsigned rounds){
    quiet=1;
    char msg[160],want[160];make_range(msg,sizeof(msg),95,'w');make_range_reply(want,sizeof(want),95,'w');
    send_wait(msg,200);expected(want,"warm-up longest accepted tag");
    stress_batch(count);
    heap_stats warmed=heap_read();heap_print("warmup",warmed);
    for(unsigned i=0;i<rounds;++i){
        stress_batch(count);
        heap_stats s=heap_read();char name[30];snprintf(name,sizeof(name),"round_%u",i+1);heap_print(name,s);
        CHECK(s.live==warmed.live,"retained heap occupied bytes stable after warm-up");
        CHECK(s.extent<=warmed.extent,"heap extent does not grow after warm-up");
    }
    quiet=0;printf("PASS %u repeated stress batches, stable live occupancy and extent\n",rounds);
}
int main(int argc,char **argv){
    if(argc<2){fprintf(stderr,"usage: %s firmware.elf [contract|stress|deep|oom] [cycles] [rounds]\n",argv[0]);return 2;}
    const char *mode=argc>2?argv[2]:"contract";
    elf_firmware_t fw={0};if(elf_read_firmware(argv[1],&fw)<0)return 2;
    for(unsigned i=0;i<fw.symbolcount;++i){
        avr_symbol_t *s=fw.symbol[i];unsigned addr=s->addr&0xffff;
        if(!strcmp(s->symbol,"__heap_start"))heap_start=addr;
        else if(!strcmp(s->symbol,"__brkval"))brk_addr=addr;
        else if(!strcmp(s->symbol,"__flp"))free_addr=addr;
        else if(!strcmp(s->symbol,"__malloc_heap_end"))heap_end_addr=addr;
        else if(!strcmp(s->symbol,"__prologue_saves__"))prologue_pc=addr;
        else if(!strcmp(s->symbol,"__epilogue_restores__"))epilogue_pc=addr;
    }
    if(!heap_start||!brk_addr||!free_addr){fprintf(stderr,"missing AVR allocator symbols\n");return 2;}
    a=avr_make_mcu_by_name("atmega328p");if(!a)return 2;
    avr_init(a);a->frequency=16000000;a->vcc=a->avcc=a->aref=5000;
    avr_load_firmware(a,&fw);a->frequency=16000000;
    // Explicit absent MPU: no virtual TWI responder. No physical hardware.
    uart_in=avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_INPUT);
    uint32_t flags=0;avr_ioctl(a,AVR_IOCTL_UART_SET_FLAGS('0'),&flags);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_OUTPUT),uart_out,NULL);
    echo_pin=avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN4);
    avr_raise_irq(echo_pin,0);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN5),trig,NULL);
    run_ms(2400);boot_count=boot_lines;clear_reply();
    CHECK(boot_count>0,"firmware startup logged with missing MPU");
    CHECK(!stby(),"safe startup");
    if(!strcmp(mode,"contract")){
        core_contract();sensor_faults();serial_faults();fuzz();known_legacy();
    }else if(!strcmp(mode,"stress")){
        memory_stress(argc>3?strtoul(argv[3],NULL,10):160,argc>4?strtoul(argv[4],NULL,10):4);
    }else if(!strcmp(mode,"oom")){
        oom_contract();
    }else if(!strcmp(mode,"deep")){
        // Nested (unsupported) value may exhaust stack. Run isolated process.
        const unsigned max_depth=argc>3?strtoul(argv[3],NULL,10):2;
        if(max_depth<1||max_depth>20)return 2;
        for(unsigned depth=1;depth<=max_depth;++depth){
            printf("DEEP-BEGIN depth=%u\n",depth);fflush(stdout);
            char msg[120];size_t pos=0;pos+=sprintf(msg+pos,"{\"H\":\"d\",\"N\":21,\"D1\":2,\"X\":");
            for(unsigned i=0;i<depth;++i)msg[pos++]='[';
            msg[pos++]='0';
            for(unsigned i=0;i<depth;++i)msg[pos++]=']';
            msg[pos++]='}';msg[pos]=0;
            send(msg);CHECK(!stby(),"nested input not movement");range();
        }
    }else return 2;
    quiet=1;heap_stats end=heap_read();quiet=0;heap_print("end",end);
    CHECK(boot_lines==boot_count,"no reboot during scenario");
    printf("MEM static=%u high_stack=%u high_extent=%u min_gap=%u pc=0x%x\n",heap_start-0x100,max_stack,max_extent,min_gap,min_gap_pc);
    printf("FRAG max_idle_holes=%u max_idle_free_storage=%u min_largest_free_payload_when_holes=%u\n",max_idle_holes,max_idle_free,min_largest_when_free==UINT_MAX?0:min_largest_when_free);
    CHECK(min_gap>0 && min_gap!=UINT_MAX,"sampled stack did not reach heap");
    printf("SUMMARY mode=%s frames=%u checks=%u xfails=%u virtual_ms=%llu\n",mode,frames,checks,xfails,(unsigned long long)(a->cycle/16000));
    avr_terminate(a);return 0;
}
