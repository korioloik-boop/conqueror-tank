// Compare the deck's MJPEG parser with the one it replaced, on the same bytes.
// Usage: node tests/mjpeg_parser_bench.js
// Desktop CPU time of splitting and copying only: no network, JPEG decoding,
// display or camera frame rate.
const fs = require('fs');
const vm = require('vm');
const page = fs.readFileSync(require('path').join(__dirname,'../deck/index.html'),'utf8');
const source = page.slice(page.indexOf('class MjpegParser {'),page.indexOf('async function loadStream()'));
const MAX_FRAME = 2 * 1024 * 1024, MAX_HEAD = 4096;
const setup = `const MAX_FRAME=${MAX_FRAME}, MAX_HEAD=${MAX_HEAD}, textDecoder=new TextDecoder();`;
const MjpegParser = vm.runInThisContext(`(()=>{${setup}${source};return MjpegParser})()`);
// The replaced reader, kept verbatim apart from the push() interface: it joined
// all pending bytes again for every network chunk.
const PreviousParser = vm.runInThisContext(`(()=>{${setup}
function headerEnd(buf) {
  for (let i=0; i+3<buf.length; i++) {
    if (buf[i]===13 && buf[i+1]===10 && buf[i+2]===13 && buf[i+3]===10) return i;
  }
  return -1;
}
return class {
  constructor() { this.pending = new Uint8Array(0); this.need = -1; }
  push(value, onFrame) {
    let {pending, need} = this;
    const next = new Uint8Array(pending.length+value.length);
    next.set(pending); next.set(value, pending.length); pending = next;
    if (pending.length > MAX_FRAME + MAX_HEAD + 65536) throw new Error("video buffer limit");
    while (true) {
      if (need < 0) {
        const i = headerEnd(pending);
        if (i < 0) {
          if (pending.length > MAX_HEAD) throw new Error("video header limit");
          break;
        }
        if (i > MAX_HEAD) throw new Error("video header limit");
        const m = /(?:^|\\r\\n)Content-Length:\\s*(\\d+)/i.exec(textDecoder.decode(pending.slice(0,i)));
        need = m ? Number(m[1]) : -1;
        if (!Number.isInteger(need) || need < 4 || need > MAX_FRAME) throw new Error("invalid frame length");
        pending = pending.slice(i+4);
      }
      if (pending.length < need) break;
      onFrame(pending.slice(0,need));
      pending = pending.slice(need); need = -1;
    }
    this.pending = pending; this.need = need;
  }
}})()`);

function stream(jpegBytes, frames, chunkBytes) {
  const parts = [];
  for (let i=0; i<frames; i++) {
    const jpeg = Buffer.alloc(jpegBytes,i%251);
    jpeg.set([255,216]); jpeg.set([255,217],jpegBytes-2);
    parts.push(Buffer.from(`\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: ${jpegBytes}\r\nX-Frame-Sequence: ${i+1}\r\n\r\n`),jpeg);
  }
  const all = new Uint8Array(Buffer.concat(parts)), chunks = [];
  for (let i=0; i<all.length; i+=chunkBytes) chunks.push(all.slice(i,i+chunkBytes));
  return chunks;
}
function measure(Parser, chunks, frames) {
  let count = 0, sum = 0;
  const parser = new Parser(), start = process.hrtime.bigint();
  for (const chunk of chunks) parser.push(chunk,bytes => { count++; sum += bytes[bytes.length>>1]; });
  const us = Number(process.hrtime.bigint()-start)/1000/frames;
  if (count !== frames) throw Error('lost pictures');
  return {us,sum};
}
const median = a => a.sort((x,y)=>x-y)[a.length>>1];
const frames = 200, rows = [];
for (const jpegKB of [20,60,150]) for (const chunkBytes of [1460,8192,65536]) {
  const chunks = stream(jpegKB*1024,frames,chunkBytes), before = [], after = [];
  for (let i=0; i<12; i++) {
    const a = measure(PreviousParser,chunks,frames), b = measure(MjpegParser,chunks,frames);
    if (a.sum !== b.sum) throw Error('pictures differ');
    if (i>1) { before.push(a.us); after.push(b.us); }  // two warm-up rounds
  }
  const old = median(before), now = median(after);
  rows.push({'JPEG KB':jpegKB,'chunk bytes':chunkBytes,'before us/frame':+old.toFixed(1),'after us/frame':+now.toFixed(1),'times less':+(old/now).toFixed(1)});
}
console.table(rows);
