#!/usr/bin/env python3
"""Read-only ATmega328P ELF memory profile. No device I/O; no firmware upload."""
import argparse, collections, pathlib, re, subprocess

ap=argparse.ArgumentParser(description=__doc__)
ap.add_argument("elf",type=pathlib.Path)
ap.add_argument("--avr-bin",type=pathlib.Path,help="Directory containing avr-size/avr-nm/avr-objdump")
ap.add_argument("--top",type=int,default=20)
a=ap.parse_args()
def run(exe,*args):
 return subprocess.check_output([str(a.avr_bin/exe) if a.avr_bin else exe,*args,str(a.elf)],text=True)
size=run("avr-size","-A")
sects={m.group(1):int(m.group(2)) for line in size.splitlines() if (m:=re.fullmatch(r"(\.\S+)\s+(\d+)\s+\d+\s*",line))}
text_size=sects.get(".text",0);data=sects.get(".data",0);bss=sects.get(".bss",0);noinit=sects.get(".noinit",0)
print(f"Flash: .text {text_size} + .data {data} = {text_size+data}/32256 bytes")
print(f"SRAM: .data {data} + .bss {bss} + .noinit {noinit} = {data+bss+noinit}/2048, remaining {2048-data-bss-noinit} (stack+heap)")
nm=run("avr-nm","--print-size","--size-sort","--radix=d","-C")
symbols=[]
for line in nm.splitlines():
 m=re.match(r"^(\d+)\s+(\d+)\s+([A-Za-z])\s+(.+)$",line)
 if m:
  addr,n,kind,name=m.groups();symbols.append((int(addr),int(n),kind,name))
for title,kinds in [("SRAM symbol sizes","bBdD"),("Flash symbol sizes","tT")]:
 print("\n"+title+" (aliases/inlined code can overlap):")
 seen=set()
 for address,n,kind,name in sorted(symbols,key=lambda s:s[1],reverse=True):
  if kind not in kinds or (address,n) in seen:continue
  seen.add((address,n))
  print(f"{n:5} B  {name}")
  if len(seen)>=a.top: break
def group(path,sym):
 p=path.replace("\\","/")
 if "ArduinoJson" in p:return "ArduinoJson"
 if "/IRremote/" in p:return "IRremote"
 if "/FastLED/" in p:return "FastLED"
 if "/libraries/Wire/" in p or "/Wire/src/" in p:return "Wire"
 if "/libraries/Servo/" in p or "/Servo/src/" in p:return "Servo"
 if re.search(r"/(?:I2Cdev|MPU6050|MPU6050_getdata)\.(?:cpp|h)$",p):return "MPU6050/I2Cdev"
 if re.search(r"/(?:ApplicationFunctionSet_xxx0|DeviceDriverSet_xxx0|PinChangeInt|ConquerorCar_Driver_20220311|RemoteLease)\.(?:cpp|h|ino)$",p): return "Robot application/drivers"
 if "avr-libc" in p or "/libgcc/" in p or "/avr/lib/" in p:return "AVR libc/compiler runtime"
 if "/cores/arduino/" in p:return "Arduino core"
 if not p:
  if re.match(r"__(?:add|sub|mul|div|cmp|fix|float|prologue|epilogue|udiv|umul|fp_|vector|ash|lshr|do_)",sym) or sym in {"malloc","free","realloc","strtod","strtoul","memcpy","memset","strcmp","strlen"}:return "AVR runtime/unmapped ISR"
 return "Other/unattributed"
counts=collections.Counter()
loc="";sym=""
for line in run("avr-objdump","-d","-l","-C","-z").splitlines():
 if (m:=re.match(r"^[0-9a-fA-F]+ <(.+)>:$",line)):
  sym=m.group(1);loc="";continue
 if (m:=re.match(r"^(.+\.(?:cpp|h|c|S|ino|hpp)):\d+(?:.*)$",line)):
  loc=m.group(1);continue
 if (m:=re.match(r"^\s*[0-9a-fA-F]+:\s+((?:[0-9a-fA-F]{2}\s+)+)",line)):
  counts[group(loc,sym)]+=len(m.group(1).split())
print("\nApproximate attribution of disassembled .text by DWARF source location:")
for name,n in counts.most_common():print(f"{n:5} B {n/text_size:6.1%}  {name}")
if (missing:=text_size-sum(counts.values())):print(f"{missing:5} B not classified by disassembly")
print("Do not treat attribution as a removable-byte forecast. LTO, shared runtime, and inlining change marginal sizes.")
