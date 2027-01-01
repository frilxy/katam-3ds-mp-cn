// For savecheck.py: plays the buttons of a log and says when the save changed.
// reads {save(base64), mask, seed, slot, frames:[[k0,k1,k2,k3,cpu]...]} and prints [frame, crc] for every change of the save memory
const zlib=require('zlib'),{Core}=require('../../port/core/tests/core.js');
(async()=>{const d=JSON.parse(require('fs').readFileSync(0));const c=await Core.open(Buffer.from(d.save,'base64'));c.start(d.mask,d.slot,d.seed);
let last=null;const see=(f)=>{const x=zlib.crc32(c.bytes('sram').subarray(0,4752));if(x!==last)console.log(f,x.toString(16).padStart(8,'0'));last=x};see(0);
d.frames.forEach((k,i)=>{c.frame(k.slice(0,4),k[4],1);see(i+1)})})();
