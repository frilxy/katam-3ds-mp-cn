// What a run with routes must give: plays the same buttons in the node build (port/core).
//   node expect.js SAVE_OUT ROUTE...    each route is a new start with the save of the one before
// Prints the state hashes, one play after the other, for check_hashes.py. SAVE_OUT is the save
// after the first route. WIDE=1: with the wide picture, by which the game then creates and removes objects.
const wide=process.env.WIDE==='1';
if(wide)process.env.KATAM_CORE=__dirname+'/../../build/game3ds/host'; // has the switch
const {Core}=require(__dirname+'/../../port/core/tests/core.js'), fs=require('fs');
const [out,...routes]=process.argv.slice(2);
(async()=>{
 let sram=Buffer.alloc(0x8000,0xff);
 for(const [i,f] of routes.entries()){
  const c=await Core.open(sram); let n=0; if(wide)c.m.HEAPU8[c.m._gPortWideView]=1;
  for(const l of fs.readFileSync(f,'utf8').trim().split('\n')){
   const [count,keys]=l.split(' ');
   for(let k=0;k<+count;k++){c.frame([parseInt(keys,16)]); if(++n%500==0)console.log('hash',n,c.hash().total)}
  }
  if(n%500)console.log('hash',n,c.hash().total);
  sram=Buffer.from(c.bytes('sram').subarray(0,0x8000)); if(!i)fs.writeFileSync(out,sram);
  console.log('--');
 }
})();
