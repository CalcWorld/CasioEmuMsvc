import assert from 'node:assert/strict'
import {stat} from 'node:fs/promises'
import {createRequire} from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
const {models}=await (await fetch(base+'/api/local/models')).json()
const model=models.find(m=>m.state==='off' && (!process.argv[2] || m.folder===process.argv[2]))
assert.ok(model,'Need an idle local model')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
let started=false
try{
  const context=await browser.newContext({locale:'en-US',hasTouch:true})
  await context.addInitScript(()=>{
    const d=new Date()
    localStorage.setItem('casioemu.startup.license.day', [d.getFullYear(),d.getMonth()+1,d.getDate()].map(x=>String(x).padStart(2,'0')).join('-'))
    localStorage.setItem('casioemu.checkUpdates','false')
    window.pulses=[]
    navigator.vibrate=ms=>{window.pulses.push(ms);return true}
  })
  const page=await context.newPage()
  const errors=[]
  page.on('pageerror',e=>errors.push(e.message))
  page.setDefaultTimeout(8000)
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
  started=true
  await page.goto(base+'/emu/#?id='+model.id)
  await page.locator('.connection-message').waitFor({state:'hidden'})
  // Large faces can still be decoding. Skip keyboard-only bindings outside the face.
  const key=(await page.waitForFunction(()=>[...document.querySelectorAll('.key')].find(el=>{
    const r=el.getBoundingClientRect()
    return r.width && r.height && el.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))
  }))).asElement()
  await key.tap()
  await page.waitForFunction(()=>window.pulses.length===1)
  const launcher=await context.newPage()
  await launcher.goto(base)
  await launcher.locator('nav button').filter({hasText:'System settings'}).click()
  await launcher.getByRole('switch',{name:'Key vibration'}).uncheck()
  await page.bringToFront()
  await key.tap()
  assert.deepEqual(await page.evaluate(()=>window.pulses),[100])
  async function download(action,suffix){
    const [file]=await Promise.all([page.waitForEvent('download'),action()])
    assert.match(file.suggestedFilename(),suffix)
    assert.ok((await stat(await file.path())).size>100)
  }
  await download(()=>page.keyboard.press('F12'),/\.png$/)
  await page.keyboard.press('Control+F12')
  await page.locator('.device-bar button[title]').waitFor()
  await page.locator('.device-menu').click()
  await page.locator('.menu button[aria-expanded]').click()
  await page.locator('#tab-hardware').click()
  await download(()=>page.locator('button[title="Ctrl+F12"]').click(),/\.(webm|mp4)$/)
  await page.locator('button[title="Ctrl+F12"]').click()
  await page.locator('.device-bar button[title]').waitFor()
  await download(()=>page.keyboard.press('Control+F12'),/\.(webm|mp4)$/)
  assert.deepEqual(errors,[])
  console.log('PASS vibration preference, LCD screenshot and shared recording',model.folder)
}finally{
  if(started)await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})
  await browser.close()
}
