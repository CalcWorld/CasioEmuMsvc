// Node 22+ with type stripping. Only use a dedicated copy of the test models.
import assert from 'node:assert/strict'
import {setTimeout as delay} from 'node:timers/promises'
import {decode,encode} from '@msgpack/msgpack'
import {Client} from '../packages/sdk/index.ts'
import {wire} from '../packages/sdk/protocol.ts'

const base=process.env.EMU_URL||'http://127.0.0.1:18796'
const models=(await (await fetch(base+'/api/local/models')).json()).models
async function until(test){
  for(let i=0;i<500;i++){
    if(test())return
    await delay(10)
  }
  throw Error('Timeout: '+test)
}
const m=models.find(m=>m.folder==='ti30xb-svg')
assert.equal(m?.state,'off')
const url=base+'/api/instances/'+m.id
const endpoint=base.replace(/^http/,'ws')+'/ws?id='+m.id
const a=new Client(), b=new Client()
let frame,peerFrame
a.onFrame=f=>frame=f
b.onFrame=f=>peerFrame=f
assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
try {
  a.connect(endpoint)
  b.connect(endpoint)
  await until(()=>frame&&peerFrame)
  const delivered=new Set()
  const release=Array.from({length:wire.slots},(_,id)=>a.subscribe('position',1,[],()=>delivered.add(id)))
  assert.throws(()=>a.subscribe('position',1,[],()=>{}),RangeError)
  await until(()=>delivered.size===wire.slots)
  for(const off of release) off()
  a.pause(true)
  await until(()=>frame.paused&&peerFrame.paused)
  assert.throws(()=>a.subscribe('cpu',61,[],()=>{}))
  const left=[],right=[],rom=[],fast=[],slow=[]
  const off=a.subscribe('memory',30,['WRAM',0x100,32],r=>left.push(r.data))
  b.subscribe('memory',30,['WRAM',0x200,64],r=>right.push(r.data))
  a.subscribe('memory',30,['Rom',0x200,16],r=>rom.push(r.data))
  a.subscribe('watch',60,[],s=>fast.push(s.instructions))
  b.subscribe('watch',15,[],s=>slow.push(s.instructions))
  await until(()=>left.length&&right.length&&rom.length&&fast.length&&slow.length)
  assert.equal(left[0].length,32)
  assert.equal(right[0].length,64)
  const old=left[0][0]
  await b.tool('poke','WRAM',0x100,old^1)
  await until(()=>left.at(-1)[0]===(old^1))
  await b.tool('poke','WRAM',0x100,old)
  await until(()=>left.at(-1)[0]===old)
  await delay(200)
  assert.equal(left.length,3)
  assert.equal(right.length,1)
  assert.equal(rom.length,1)
  // A periodic read cannot invoke a mutating tool.
  let invalid
  a.socket.addEventListener('message',e=>{
    const packet=decode(e.data)
    if(packet[0]==='update'&&packet[1]===15)invalid=packet[4]
  })
  a.socket.send(encode(['subscribe',15,1,30,'poke','WRAM',0x100,old^1]))
  await until(()=>invalid==='invalid')
  assert.equal((await a.tool('memory','WRAM',0x100,1)).data[0],old)
  // Increment WRAM and branch back. Restore the temporary ROM patch before exit.
  const saved=rom[0].slice(0,6)
  const program=[1,8,0,0,0,0xf1]
  for(const [i,v] of program.entries())await a.tool('poke','Rom',0x200+i,v)
  await until(()=>rom.at(-1).slice(0,6).every((v,i)=>v===program[i]))
  for(const reg of ['R0','R2','R3','PC'])
    assert.equal((await a.debug('write',reg,reg==='PC'?0x100:0)).error,'')
  const n=rom.length
  a.pause(false)
  await until(()=>!frame.paused&&fast.at(-1)>0)
  await delay(100)
  const start=[fast.length,slow.length,left.length],time=performance.now()
  await delay(2000)
  const seconds=(performance.now()-time)/1000
  const rates=[fast,slow,left].map((items,i)=>Math.round((items.length-start[i])/seconds))
  console.log('updates/s watch@60 watch@15 WRAM@30',rates)
  assert.ok(rates[0]>30&&rates[0]<=62)
  assert.ok(rates[1]>6&&rates[1]<=17)
  assert.ok(rates[2]>0&&rates[2]<=32)
  assert.equal(rom.length,n)
  a.pause(true)
  await until(()=>frame.paused)
  await delay(80)
  const paused=fast.length
  await delay(200)
  assert.equal(fast.length,paused)
  await a.debug('step')
  await until(()=>fast.length>paused)
  off()
  const count=left.length
  let replacement
  a.subscribe('memory',30,['DRAM',0x1000,47],r=>replacement=r.data)
  await until(()=>replacement?.length===47)
  replacement=undefined
  a.socket.close()
  await until(()=>replacement?.length===47)
  assert.equal(left.length,count)
  for(const [i,v] of saved.entries())await b.tool('poke','Rom',0x200+i,v)
  await until(()=>rom.at(-1).slice(0,6).every((v,i)=>v===saved[i]))
  a.reset()
  console.log('PASS isolated subscriptions, paused edits, slot reuse, reconnect, ROM and step')
}finally{
  a.close()
  b.close()
  await fetch(url,{method:'DELETE'})
}
