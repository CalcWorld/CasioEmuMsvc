// Run against the synthetic nX fixture from d1_native_regression.py --points-browser.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {base,models,connect,until} from './debug-client.mjs'
assert.ok(process.env.EMU_URL)
const {chromium}=createRequire(import.meta.url)('playwright')
const model=models.find(m=>m.folder==='fixture-cwii')
const endpoint=base+'/api/instances/'+model.id
const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM})
let client
try {
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
  client=connect(model.id)
  await until(()=>client.frame)
  client.send('pause',true)
  await until(()=>client.frame[2])
  const send=(...args)=>client.debug(...args)
  const req=async(...args)=>{
    const result=await send(...args)
    assert.equal(result.error,'',JSON.stringify(args))
    return result.data
  }
  const tool=(...args)=>req('tool',...args)
  const A=0x9010,B=0x9011
  const targets=[[A,false],[A,true],[B,false]]
  await req('step') // Consume the pending guest reset before installing points.
  for(const [address,write] of targets)await tool('break',address,write,false,true,false,false,0,255,0)
  for(const pc of [0x120,0x124,0x128]){
    await req('write','PC',pc)
    await req('step')
  }
  const counts=async()=>{
    const out=[]
    for(const [a,w] of targets)out.push((await tool('hits',a,w)).length)
    return out
  }
  assert.deepEqual(await counts(),[1,1,1])
  for(const bad of [[A],[A,'false'],[-1,false],[0x100000,false],[A,false,0]]){
    assert.ok((await send('tool','clear',...bad)).error)
    assert.deepEqual(await counts(),[1,1,1])
  }
  const page=await browser.newPage({viewport:{width:1440,height:900},locale:'en-US'})
  await page.goto(base+'/debugger/?id='+model.id)
  await page.locator('#tab-points').click()
  const panel=page.locator('#panel-points')
  await panel.getByRole('button',{name:/^R 09010 × 1$/}).click()
  await panel.getByRole('button',{name:/^PC /}).waitFor()
  await panel.getByRole('button',{name:/Clear Logs/i}).click()
  await panel.getByRole('button',{name:/^PC /}).waitFor({state:'hidden'})
  assert.deepEqual(await counts(),[0,1,1])
  await tool('clear')
  assert.deepEqual(await counts(),[0,0,0])
  console.log('PASS Chromium clear selected nX read only; other records, invalid arguments, and legacy global clear')
} finally {
  client?.ws.close()
  await browser.close()
  await fetch(endpoint,{method:'DELETE'})
}
