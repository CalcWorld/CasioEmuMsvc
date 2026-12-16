// Two isolated workers, two clients observing the first worker.
import {base,connect,models,until} from './debug-client.mjs'
import {Client} from '../packages/sdk/index.ts'
import {setTimeout as delay} from 'node:timers/promises'
import assert from 'node:assert/strict'
assert.ok(process.env.EMU_URL)
const group=[5,4].map(hw=>models.find(m=>m.hardware===hw && m.state==='off'))
const opened=[],observer=new Client()
async function open(m){
  const url=base+'/api/instances/'+m.id
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
  const a=connect(m.id)
  opened.push([url,a])
  await until(()=>a.frame)
  return async(...args)=>{
    const out=await a.debug('tool',...args)
    assert.equal(out.error,'',args[0])
    return out.data
  }
}
try{
  const a=await open(group[0]),b=await open(group[1])
  const initial=await b('snapshots'),otherHw=await b('hardware')
  let tree,hw,frame
  observer.onFrame=f=>frame=f
  observer.connect(base.replace(/^http/,'ws')+'/ws?id='+group[0].id)
  observer.subscribe('snapshots',2,[],v=>tree=v)
  observer.subscribe('hardware',5,[],v=>hw=v)
  await until(()=>hw && tree && frame)
  await delay(1400)
  observer.pause(true)
  await until(()=>frame.paused)
  const before=frame.resetId
  await a('configure','cps',20)
  await until(()=>hw.cps===1048576)
  const addr=0xf820
  const value=async()=>(await a('memory','All',addr,1)).data[0]
  const old=await value()
  const root=await a('snapshotSave',0,'同步测试')
  await until(()=>tree.some(n=>n[0]===root))
  await a('poke','All',addr,old^255)
  assert.notEqual(await value(),old)
  await observer.tool('snapshotLoad',root)
  await until(()=>frame.resetId!==before)
  assert.equal(await value(),old)
  // Force multiple WS blocks even when the initial tree is empty.
  // Archive sizes differ by model. Grow the tree until a second block is required.
  let bytes,branches=0
  do {
    for(let i=0;i<14;i++)await a('snapshotSave',root,'branch-'+branches++)
    bytes=await observer.exportSnapshots(root,true)
  }while(bytes.length<=262144 && branches<56)
  assert.ok(bytes.length>262144)
  await observer.importSnapshots(bytes)
  const merged=await a('snapshots')
  const clone=merged.at(-branches-1)[0]
  assert.ok(merged.slice(-branches).every(n=>n[1]===clone))
  await a('snapshotDelete',clone)
  await a('snapshotDelete',root)
  await until(()=>!tree.some(n=>n[0]===root))
  assert.deepEqual(await b('snapshots'),initial)
  assert.deepEqual(await b('hardware'),otherHw)
  observer.pause(false)
  await until(()=>!frame.paused)
  const live=await a('snapshotSave',0,'live')
  await a('snapshotLoad',live)
  await a('snapshotDelete',live)
  assert.equal(frame.paused,false)
  console.log('PASS live save/load, LCD RAM, multi-client sync, multi-worker isolation, archive bytes',bytes.length)
}finally{
  observer.close()
  for(const [url,a] of opened){
    a.ws.close()
    await fetch(url,{method:'DELETE'})
  }
}
