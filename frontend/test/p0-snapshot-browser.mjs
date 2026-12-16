// Actual browser and native service; controlled delivery of a previously valid
// snapshot-table update reproduces a stale-selection race after Save.
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import {createRequire} from 'node:module'
import {encode,decode} from '@msgpack/msgpack'
import {base,models} from './debug-client.mjs'

const {chromium}=createRequire(import.meta.url)('playwright')
assert.equal(models.length,1)
const model=models[0]
const disk=path.join(process.env.CASIOEMU_TEST_MODEL_DIR,model.folder,'snapshots.snapshot')
const fault=process.env.CASIOEMU_TEST_SNAPSHOT_FAULT, trace=process.env.CASIOEMU_TEST_SNAPSHOT_TRACE
const before=process.env.CASIOEMU_TEST_SNAPSHOT_BROWSER==='before'
const endpoint=base+'/api/instances/'+model.id
const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM})
try{
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
  const page=await browser.newPage({locale:'en-US',viewport:{width:1100,height:850}})
  const errors=[]
  page.on('pageerror',e=>errors.push(e.message))
  let subscribed=0, replayed=0
  await page.routeWebSocket(/\/ws\?id=/,route=>{
    const server=route.connectToServer()
    let slot, generation, lastTable, saveId, holdUntil=0
    route.onMessage(bytes=>{
      const msg=decode(bytes)
      if(msg[0]==='subscribe' && msg[4]==='snapshots'){
        slot=msg[1];generation=msg[2];subscribed++
      }
      if(msg[0]==='debug' && msg[3]==='snapshotSave')saveId=msg[1]
      server.send(bytes)
    })
    server.onMessage(bytes=>{
      const msg=decode(bytes)
      if(msg[0]==='debug' && msg[1]===saveId && !msg[2] && Number.isInteger(msg[6])){
        route.send(bytes)
        assert.ok(lastTable,'initial real snapshot stream packet')
        // A queued old stream update arriving just after the successful reply
        // must not clear the ID while the authoritative update is in flight.
        route.send(lastTable)
        replayed++
        holdUntil=Date.now()+350
      }else if(msg[0]==='update' && msg[1]===slot && msg[2]===generation){
        lastTable=Buffer.from(encode(msg))
        const wait=holdUntil-Date.now()
        if(wait>0)setTimeout(()=>route.send(bytes),wait)
        else route.send(bytes)
      }else route.send(bytes)
    })
  })
  await page.goto(base+'/debugger/?id='+model.id)
  await page.locator('#tab-snapshots').click()
  const panel=page.locator('#panel-snapshots')
  const row=panel.locator('.row button[aria-pressed]')
  const input=panel.locator('form input').first()
  const save=panel.locator('form button').first()
  const alert=panel.locator('[role=alert]')
  await panel.locator('.tree button').first().waitFor()
  assert.ok(subscribed)
  fs.writeFileSync(trace,'')
  fs.writeFileSync(fault,'rename')
  try{
    await input.fill('P0 browser snapshot')
    await save.click()
    await alert.waitFor()
    assert.equal(await row.count(),0)
    assert.equal(fs.existsSync(disk),false)
    assert.match(fs.readFileSync(trace,'utf8'),/rename/)
    assert.equal(await input.inputValue(),'P0 browser snapshot')
  }finally{
    fs.rmSync(fault,{force:true})
  }
  await save.click()
  await row.getByText('P0 browser snapshot').waitFor()
  await alert.waitFor({state:'detached'})
  assert.equal(replayed,1)
  assert.equal(await row.count(),1)
  assert.equal(fs.readFileSync(disk).readBigUInt64LE(8),1n)
  if(before){
    assert.equal(await panel.locator('.detail').count(),0,'old frontend loses selected preview on a stale table')
    console.log('BASELINE FRONTEND CONFIRMED:',model.folder,'queued old update cleared successful save selection')
  }else{
    await panel.locator('.detail b').getByText('#1 · P0 browser snapshot').waitFor()
    await page.waitForFunction(()=>{
      const c=document.querySelector('#panel-snapshots .detail canvas')
      return c?.getContext('2d')?.getImageData(0,0,1,1).data[3]>0
    })
    console.log('PASS real HTML Snapshot error, retry ID 1, stale update and actual preview canvas:',model.folder)
  }
  assert.deepEqual(errors,[])
}finally{
  fs.rmSync(fault,{force:true})
  await browser.close()
  await fetch(endpoint,{method:'DELETE'})
}
