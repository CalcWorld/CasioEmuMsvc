// The harness supplies only synthetic ROMs and a dedicated loopback server.
import assert from 'node:assert/strict'
import {base,models,connect,until} from './debug-client.mjs'
assert.ok(process.env.EMU_URL)
const model = models.find(m=>m.folder==='fixture-cwii')
const flash = models.find(m=>m.folder==='fixture-5800p')
assert.ok(model && flash)
const instance = m => base+'/api/instances/'+m.id
const request = (m,method) => fetch(instance(m),{method,signal:AbortSignal.timeout(10000)})
async function start(m) {
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id,signal:AbortSignal.timeout(10000)})).status,204)
  const c = connect(m.id)
  await until(()=>c.frame)
  c.send('pause',true)
  await until(()=>c.frame[2])
  return c
}
const raw = async(c,...command)=>{
  const r=await c.debug(...command)
  assert.equal(r.error,'',JSON.stringify(command))
  return r
}
const tool = async(c,...command)=>(await raw(c,'tool',...command)).data
let a,b,f
try {
  a=await start(model)
  b=connect(model.id)
  await until(()=>b.frame&&b.frame[2])
  console.log('PASS two live SDK clients')
  let seen=a.frame[6]
  a.send('reset')
  await until(()=>a.frame[6]!==seen && a.frame[2])
  await tool(a,'exec',0x110,false,true,0)
  await raw(a,'step')
  assert.equal((await tool(a,'watch')).pc,0x110)
  assert.equal((await tool(a,'watch')).reason,'execution')
  assert.equal((await tool(b,'points')).exec[0][0],0x110)
  const same=(await tool(b,'code',0x110,true,12)).rows
  assert.ok(same.some(row=>row[0]===0x110 && row[2].includes('RT')))
  await tool(a,'exec',0x110,true)
  console.log('PASS native SDK breakpoint and shared disassembly')

  const ram=(await tool(a,'caps')).spaces.find(s=>s[0]==='Ram')[1]
  const at=ram+32
  const old=(await tool(a,'memory','Ram',at,1)).data[0]
  await tool(a,'break',at,false,false,true,true,false,0,255,0)
  await tool(a,'lock',at,'track')
  await tool(a,'lock',at,'freeze',0x55)
  assert.equal((await tool(b,'locks'))[0][1],0x55)
  assert.equal((await tool(b,'memory','Ram',at,1)).data[0],old)
  assert.deepEqual(await tool(a,'hits',at,false),[])
  assert.equal((await tool(b,'bitmap',at,1))[0],old)
  await tool(a,'lock',at,'delete')
  await tool(a,'break',at,false,true)
  console.log('PASS native SDK absolute peek, watches and bitmap')

  await tool(a,'callControl','start',null,null)
  await raw(a,'write','PC',0x100)
  await raw(a,'step')
  await tool(a,'callControl','stop')
  let calls=await tool(b,'calls',null,0)
  assert.equal(calls.total,1)
  assert.deepEqual(calls.rows,[[0x110,1]])
  assert.equal(typeof await tool(b,'callStack',calls.epoch,0x110,0),'string')
  await tool(a,'callControl','clear')
  assert.ok((await b.debug('tool','callStack',calls.epoch,0x110,0)).error)
  assert.equal((await tool(a,'variables')).rows.at(-1)[0],'Theta')
  assert.ok((await tool(a,'labels')).length>0)
  console.log('PASS native SDK call capture, epoch, variable and label data')

  f=await start(flash)
  const root=await tool(f,'files',0,0)
  assert.equal(root.at,0x40060)
  const bad=await f.debug('tool','files',0x47fff,1)
  assert.equal(bad.error,'invalid')
  console.log('PASS live native 5800P directory, malformed request rejected')
} finally {
  for(const client of [a,b,f]) client?.ws.close()
  for(const m of [model,flash]) assert.equal((await request(m,'DELETE')).status,204)
}
