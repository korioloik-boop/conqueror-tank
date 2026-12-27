#pragma once
#include <stddef.h>
#include <string.h>
namespace wifi_setup {
// Strict bounded application/x-www-form-urlencoded. Decode exactly once and
// reject missing/duplicate fields, truncated escapes, NUL and control bytes.
struct Form { char op[10], name[33], key[64]; };
inline int hex(char c) {
  return c >= '0' && c <= '9' ? c-'0' : c >= 'A' && c <= 'F' ? c-'A'+10 :
         c >= 'a' && c <= 'f' ? c-'a'+10 : -1;
}
inline bool decode(const char *p, const char *end, char *out, size_t cap) {
  size_t used = 0;
  while (p != end) {
    unsigned char c = *p++;
    if (c == '+') c = ' ';
    else if (c == '%') {
      if (end - p < 2 || hex(p[0]) < 0 || hex(p[1]) < 0) return false;
      c = static_cast<unsigned char>(hex(p[0])*16 + hex(p[1])); p+=2;
    }
    if (c < 32 || c == 127 || used+1 >= cap) return false;
    out[used++]=static_cast<char>(c);
  }
  out[used]=0;
  return true;
}
inline bool parse(const char *p, size_t size, Form &out) {
  unsigned seen=0; const char *end=p+size;
  if (!size || end[-1]=='&') return false;
  while (p < end) {
    const char *sep=static_cast<const char *>(memchr(p,'&',end-p));
    if (!sep) sep=end;
    const char *eq=static_cast<const char *>(memchr(p,'=',sep-p));
    if (!eq) return false;
    unsigned bit; char *dest; size_t cap;
    if (eq-p==2 && !memcmp(p,"op",2)) { bit=1;dest=out.op;cap=sizeof(out.op); }
    else if (eq-p==4 && !memcmp(p,"name",4)) { bit=2;dest=out.name;cap=sizeof(out.name); }
    else if (eq-p==3 && !memcmp(p,"key",3)) { bit=4;dest=out.key;cap=sizeof(out.key); }
    else return false;
    if ((seen&bit) || !decode(eq+1,sep,dest,cap)) return false;
    seen|=bit; p=sep==end ? end : sep+1;
  }
  return seen==7;
}
}
