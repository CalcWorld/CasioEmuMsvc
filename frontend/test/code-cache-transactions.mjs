// Real native service + enabled MCP, using only the generated debugger fixture.
// Run against a dedicated local test server with fixture-browser initially off.
import assert from 'node:assert/strict'
import {setTimeout as delay} from 'node:timers/promises'
import {base,connect,models,until} from './debug-client.mjs'
const get=async path=>(await fetch(base+path)).json()
const mcp=(await get('/api/plugins')).find(p=>p.id==='MCP')
assert.ok(mcp?.enabled&&!mcp.failure,'Enable MCP only on the synthetic test server')
const endpoint=mcp.activePort?'http://127.0.0.1:'+mcp.activePort+'/mcp':base+'/mcp'
const model=models.find(m=>m.folder==='fixture-browser')
assert.equal(model?.state,'off','dedicated synthetic model required')
const call=async(name,args)=>{
  const response=await fetch(endpoint,{method:'POST',headers:{'Content-Type':'application/json',Accept:'application/json, text/event-stream'},
    body:JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name,arguments:{instanceId:model.id,...args}}})})
  assert.equal(response.status,200)
  const body=await response.json()
  assert.ok(!body.error,JSON.stringify(body.error))
  assert.equal(body.result.isError,false,body.result.content[0].text)
  return JSON.parse(body.result.content[0].text)
}
const tool=async(c,...args)=>{
  const r=await c.debug('tool',...args)
  assert.equal(r.error,'',args[0])
  return r.data
}
assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
let a,b,c
try{
  a=connect(model.id);b=connect(model.id)
  await until(()=>a.frame&&b.frame)
  a.send('pause',true);await until(()=>a.frame[2]&&b.frame[2])
  const before=await tool(a,'code',0x180,true,32,true)
  await tool(b,'code',0x180,true,32,true)
  // Each MCP disassemble performs two separate temporary native code RPCs.
  // Return value and owner retirement must both be correct.
  const expected=await call('disassemble',{address:0x180,count:12})
  assert.equal(expected.rows[0][0],0x180)
  assert.equal(expected.rows.length,12)
  for(let i=0;i<5;i++)assert.deepEqual(await call('disassemble',{address:0x180,count:12}),expected)
  assert.equal(await tool(a,'releaseCode'),false,'other GUI user still owns cache')
  assert.equal(await tool(b,'releaseCode'),true,'temporary MCP readers leaked code ownership')
  assert.deepEqual(await tool(a,'code',0x180,true,32,true),before)
  // Disconnect also retires persistent ownership, and a new reader can reuse
  // the cache without retaining an orphan owner. Idle expiry is tested natively.
  a.ws.close();await delay(250)
  c=connect(model.id);await until(()=>c.frame)
  assert.deepEqual(await tool(c,'code',0x180,true,32,true),before)
  assert.equal(await tool(c,'releaseCode'),true)
  console.log('PASS real MCP disassembly, two persistent GUI readers, explicit release and disconnect')
}finally{
  for(const client of [a,b,c])client?.ws.close()
  assert.equal((await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})).status,204)
}
