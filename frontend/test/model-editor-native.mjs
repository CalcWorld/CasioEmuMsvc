// Invoke through native_server_smoke.py --browser, which owns the entire
// loopback service, generates the model and ROM, and cleans up all files.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readdirSync, readFileSync, rmSync, statSync, writeFileSync} from 'node:fs'
import {join} from 'node:path'
import {setTimeout as delay} from 'node:timers/promises'
import {decode} from '@msgpack/msgpack'

const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL
const models=process.env.CASIOEMU_TEST_MODELS
const serverPid=process.env.CASIOEMU_TEST_SERVER_PID
const pauseFile=process.env.CASIOEMU_TEST_PAUSED_PID
assert.ok(base && models && /^\d+$/.test(serverPid??''),'Run through native_server_smoke.py --browser')
const origin=new URL(base)
assert.equal(origin.protocol,'http:')
assert.equal(origin.hostname,'127.0.0.1')

async function until(check,label,ms=7000) {
  const end=Date.now()+ms
  while(Date.now()<end){
    const result=await check()
    if(result) return result
    await delay(30)
  }
  assert.fail(label)
}

function ownedWorkerPid() {
  // Some Linux kernels do not provide /proc/.../task/.../children.
  // The worker's identity is now in the inherited pipe, not argv. Read
  // command lines only for children of this temporary single-worker server.
  const matches=readdirSync('/proc').filter(pid=>/^\d+$/.test(pid)).filter(pid=>{
    try {
      const info=readFileSync('/proc/'+pid+'/status','utf8')
      if(info.match(/^PPid:\s*(\d+)$/m)?.[1]!==serverPid) return false
      return readFileSync('/proc/'+pid+'/cmdline','utf8').split('\0')
        .includes('worker=ipc')
    } catch(e) { if(e.code==='ENOENT'||e.code==='ESRCH')return false; throw e }
  }).map(Number)
  assert.equal(matches.length,1,'expected exactly one owned worker for the fixture')
  return matches[0]
}

const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
let pausedPid
try {
  const context=await browser.newContext({locale:'en-US',viewport:{width:1250,height:950}})
  context.setDefaultTimeout(9000)
  // All launcher/editor/device/worker traffic is real. Only suppress the
  // optional upstream release check, and block non-loopback page requests.
  await context.route('**/*',route=>{
    const url=new URL(route.request().url())
    if(url.origin!==origin.origin) return route.abort()
    if(url.pathname==='/api/startup/update') return route.fulfill({status:204})
    return route.continue()
  })
  await context.addInitScript(()=>{
    const d=new Date()
    const date=[d.getFullYear(),d.getMonth()+1,d.getDate()].map(n=>String(n).padStart(2,'0')).join('-')
    try { localStorage.setItem('casioemu.startup.license.day',date) } catch {}
  })
  const traces=new WeakMap()
  context.on('page',page=>{
    const trace={model:null,frame:null}
    traces.set(page,trace)
    page.on('websocket',socket=>{
      if(new URL(socket.url()).pathname!=='/ws') return
      socket.on('framereceived',({payload})=>{
        assert.ok(Buffer.isBuffer(payload))
        const frame=decode(payload)
        if(frame[0]==='model') trace.model=frame
        if(frame[0]==='frame') trace.frame=frame
      })
    })
  })
  const launcher=await context.newPage()
  await launcher.goto(base)
  const card=launcher.locator('.cards article').filter({has:launcher.locator('.folder').filter({hasText:/^fixture-browser$/})})
  const launch=card.getByRole('button',{name:'Launch',exact:true})
  const enter=card.getByRole('button',{name:'Enter',exact:true})
  const stop=card.getByRole('button',{name:'Stop',exact:true})
  await launch.waitFor()
  const json=async path=>{
    const r=await context.request.get(base+path)
    assert.equal(r.status(),200,path)
    return r.json()
  }
  const catalogue=async()=> (await json('/api/local/models')).models.find(x=>x.folder==='fixture-browser')
  const id=(await catalogue()).id
  const instancePath='/api/instances/'+id
  const savedPanel='/api/local/models/'+id+'/panel'
  const editorPath='/api/local/editor/'+id
  const instance=async()=> (await json('/api/instances')).instances.find(m=>m.id===id)
  const activePanel=()=>context.request.get(base+instancePath+'/panel').then(r=>r.text())
  const statusPath=new URL(base+instancePath).pathname
  const clickStop=async()=>{
    const response=launcher.waitForResponse(r=>new URL(r.url()).pathname===statusPath && r.request().method()==='DELETE')
    await stop.click()
    return (await response).status()
  }
  const open=async()=>{
    const [popup]=await Promise.all([launcher.waitForEvent('popup'),launch.click()])
    await popup.waitForURL(u=>u.pathname==='/emu/' && new URLSearchParams(u.hash.slice(2)).get('id')===id)
    const trace=await until(()=>traces.get(popup)?.frame&&traces.get(popup)?.model&&traces.get(popup),'missing real model or first LCD frame')
    assert.equal(trace.frame[3].length,trace.model[6]*trace.model[7])
    assert.ok(trace.frame[1]>0)
    await popup.locator('canvas.lcd').waitFor({state:'visible'})
    await launcher.waitForFunction(id=>JSON.parse(localStorage.getItem('recentModels')??'[]').includes(id),id)
    await enter.waitFor()
    return {popup,trace}
  }
  // F820 bit 1 is dot 6 of the first body row. Adjacent dot 7 is bit 0
  // and never set by this synthetic ROM, so it is a simultaneous neutral
  // reference even when a slow Debug worker is still settling its LCD.
  const dot=6, reference=7
  const frameDelta=trace=>trace.frame[3][dot]-trace.frame[3][reference]
  const canvasLcd=(popup,pressed)=>popup.locator('canvas.lcd').evaluate((canvas,{dot,pressed})=>{
    const d=canvas.getContext('2d').getImageData(dot,0,2,1).data
    return d[7]>0 && (pressed ? d[3]-d[7]>10 : Math.abs(d[3]-d[7])<=5)
  },{dot,pressed})
  async function verifyKey(popup,trace,binding) {
    await until(()=>!trace.frame[5].length && trace.frame[3][reference]>0 && Math.abs(frameDelta(trace))<=5,
      'synthetic LCD did not initialize at neutral contrast')
    await until(()=>canvasLcd(popup,false),
      'neutral LCD contrast was not rendered')
    const sequence=trace.frame[1]
    await popup.keyboard.down(binding)
    try {
      const pressed=await until(()=>trace.frame[1]>sequence && trace.frame[5].includes(0x11) &&
        trace.frame[3][reference]>0 && frameDelta(trace)>10 && trace.frame,
        'key did not change the worker LCD relative to its neutral reference')
      await until(()=>canvasLcd(popup,true),
        'worker key-specific LCD change not rendered by the Vue canvas')
      assert.equal(pressed[5].length,1)
    } finally { await popup.keyboard.up(binding) }
    await until(()=>!trace.frame[5].length && trace.frame[3][reference]>0 && Math.abs(frameDelta(trace))<=5,
      'LCD/key did not return to the neutral reference')
    await until(()=>canvasLcd(popup,false),
      'released worker LCD not rendered at neutral contrast')
  }

  const first=await open()
  assert.equal(first.trace.model[2],'Browser fixture')
  assert.deepEqual(first.trace.model[4],[0,0,200,100])
  assert.equal(first.trace.model[5][0][1],'1')
  await verifyKey(first.popup,first.trace,'1')
  console.log('PASS Vue launcher, real WebSocket first frame and keyboard → guest ROM → visible LCD dot')

  const oldThumbnail=await card.locator('img').getAttribute('src')
  await card.locator('.model-options').click()
  await card.locator('[data-editor-open]').click()
  await launcher.getByRole('textbox',{name:'Name',exact:true}).fill('Saved browser fixture')
  await launcher.getByRole('textbox',{name:'Interface Texture Path',exact:true}).fill('updated.svg')
  await launcher.getByRole('tab',{name:'Sprites',exact:true}).click()
  await launcher.locator('.editor-inspector select').selectOption('rsd_interface')
  await launcher.getByRole('spinbutton',{name:'Destination rectangle W',exact:true}).fill('240')
  await launcher.getByRole('spinbutton',{name:'Destination rectangle H',exact:true}).fill('120')
  await launcher.locator('#model-editor-tab-keys').click()
  await launcher.locator('[data-key-index="0"]').click()
  await launcher.locator('#editor-key-binding').fill('F8')
  const put=launcher.waitForResponse(r=>new URL(r.url()).pathname===editorPath&&r.request().method()==='PUT')
  await launcher.locator('.editor-actions .save').click()
  assert.equal((await put).status(),200)
  await launcher.locator('.editor-actions button.save').filter({hasText:/^Saved$/}).waitFor()
  await launcher.locator('button.editor-back').click()
  await until(async()=>await card.locator('img').getAttribute('src')!==oldThumbnail,'saved thumbnail URL did not change')
  // Decode on the launcher too, so a new URL alone is insufficient.
  assert.deepEqual(await card.locator('img').evaluate(async img=>{
    await img.decode()
    const ctx=document.createElement('canvas').getContext('2d')
    ctx.drawImage(img,0,0)
    return Array.from(ctx.getImageData(0,0,1,1).data)
  }),[20,72,172,255])
  const saved=await catalogue(), savedConfig=await json(editorPath)
  assert.deepEqual([saved.name,saved.width,saved.height],['Saved browser fixture',240,120])
  assert.equal(saved.activePresentation.name,'Browser fixture')
  assert.deepEqual(saved.activePresentation.face,[0,0,200,100])
  assert.notEqual(saved.activePresentation.panelRevision,saved.panelRevision)
  assert.equal(saved.panelRevision,savedConfig.panelRevision)
  assert.match(await (await context.request.get(base+savedPanel+'?v='+saved.activePresentation.panelRevision)).text(),/#283343/)
  assert.equal(savedConfig.general.interfacePath,'updated.svg')
  assert.match(await activePanel(),/#283343/)
  assert.match(await (await context.request.get(base+savedPanel)).text(),/#1448ac/)
  assert.equal(await first.popup.title(),'Browser fixture')
  assert.equal(await first.popup.locator('svg.keypad').getAttribute('viewBox'),'0 0 200 100')
  await verifyKey(first.popup,first.trace,'1')
  console.log('PASS same-page editor save updates catalogue/thumbnail but running presentation, asset and key stay unchanged')

  if(process.platform==='linux'){
    // Pause the single child of this temporary harness, not an arbitrary PID.
    // Its real graceful stop (including RAM save) cannot finish until resumed.
    const pid=ownedWorkerPid()
    const ram=join(models,'fixture-browser','ram.dmp')
    const savedAt=()=>{try{return statSync(ram).mtimeMs}catch(e){if(e.code==='ENOENT')return 0;throw e}}
    const beforeStop=savedAt()
    assert.ok(pauseFile)
    writeFileSync(pauseFile,String(pid))
    process.kill(pid,'SIGSTOP')
    pausedPid=pid
    const pendingStop=clickStop()
    await until(async()=>await stop.isDisabled() && await enter.isDisabled(),
      'Stop and Enter must be disabled during the stop request')
    assert.equal(await pendingStop,202)
    assert.equal((await instance()).state,'closing')
    assert.equal((await catalogue()).state,'closing')
    // The API can safely receive a repeated request. The launcher must
    // keep its two original buttons disabled instead of offering a retry.
    assert.equal((await context.request.delete(base+instancePath)).status(),202)
    assert.deepEqual(await card.locator('.launch-group button').allTextContents(),['Stop','Enter'])
    assert.ok(await stop.isDisabled())
    assert.ok(await enter.isDisabled())
    assert.doesNotMatch(await card.innerText(),/\bStopping\b/)
    assert.equal(first.popup.isClosed(),false)
    const closed=first.popup.waitForEvent('close',{timeout:12000})
    process.kill(pid,'SIGCONT')
    pausedPid=undefined
    rmSync(pauseFile,{force:true})
    await closed
    await launch.waitFor()
    assert.ok(await launch.isEnabled())
    assert.equal(await stop.count(),0)
    assert.equal(await instance(),undefined)
    assert.ok(savedAt()>beforeStop,'normal native shutdown did not write RAM')
    console.log('PASS real slow local stop: 202 twice; Stop/Enter disabled without a status label; popup held until exit and normal RAM save')
  } else {
    console.log('SKIP deterministic paused-worker 202 (requires Linux /proc and process signals)')
    assert.equal(await clickStop(),204)
    await launch.waitFor()
  }

  const second=await open()
  assert.equal(second.trace.model[2],'Saved browser fixture')
  assert.deepEqual(second.trace.model[4],[0,0,240,120])
  assert.equal(second.trace.model[5][0][1],'F8')
  assert.match(await activePanel(),/#1448ac/)
  assert.equal(await second.popup.title(),'Saved browser fixture')
  await verifyKey(second.popup,second.trace,'F8')
  const closed=second.popup.waitForEvent('close')
  assert.equal(await clickStop(),204)
  await closed
  assert.equal(await instance(),undefined)
  console.log('PASS stop/restart loads saved model, dimensions, asset and input; normal stop returns 204')
} finally {
  if(pausedPid) {
    process.kill(pausedPid,'SIGCONT')
    rmSync(pauseFile,{force:true})
  }
  await browser.close()
}
