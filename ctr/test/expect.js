// What single.txt must give: runs the same buttons in the node build (port/core).
//   node expect.js <save out>    prints the state hashes, writes the save after route.txt
const {Core}=require(__dirname+'/../../port/core/tests/core.js'); const fs=require('fs');
const P=__dirname+'/../..';
(async()=>{ let sram=Buffer.alloc(0x8000,0xff);
 for(const f of ['route.txt','route2.txt']){ const c=await Core.open(sram); let n=0;
  for(const l of fs.readFileSync(P+'/ctr/test/'+f,'utf8').trim().split('\n')){const [a,k]=l.split(' ');for(let i=0;i<+a;i++){c.frame([parseInt(k,16)]);if(++n%500==0)console.log('hash',n,c.hash().total)}}
  if(f=='route.txt'){ sram=Buffer.from(c.bytes('sram').subarray(0,0x8000)); fs.writeFileSync(process.argv[2],sram)} console.log('--')}
})();
