// Attach to a fresh webview=1 launcher with WebView2 remote debugging enabled for this test only.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {setTimeout as delay} from 'node:timers/promises'
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:8797'
const folder=process.argv[2]
assert.ok(folder && process.env.WEBVIEW_CDP,'Specify WEBVIEW_CDP and a local model folder')
let browser
// Newly created native controllers appear in the target list before Playwright
// knows about them. Reattach after creation to pick up each WebView2 page.
const targets=async()=> (await fetch(process.env.WEBVIEW_CDP+'/json/list')).json()
async function attach(match) {
  await until(async()=> (await targets()).some(match),'missing WebView2 target')
  await browser?.close()
  browser=await chromium.connectOverCDP(process.env.WEBVIEW_CDP)
  const context=browser.contexts()[0]
  context.setDefaultTimeout(8000)
  return context.pages()
}
async function until(check,label) {
  for(let n=0;n<100;n++){
    const value=await check()
    if(value)return value
    await delay(100)
  }
  throw new Error(label)
}
const list=async()=> (await (await fetch(base+'/api/instances')).json()).instances
try{
  assert.deepEqual(await list(),[],'Use an idle test service')
  const root=p=>p.url()===base+'/'
  const launcher=(await attach(p=>p.url===base+'/')).find(root)
  const model=page=>page.locator('article').filter({has:page.locator('.folder').getByText(folder,{exact:true})})
  await launcher.locator('.folder').first().waitFor()
  for(let i=0;i<2 && await launcher.locator('dialog[open]').count();i++)
    await launcher.keyboard.press('Escape')
  const card=model(launcher)
  await card.waitFor()
  assert.equal(await card.locator('.stop').count(),0,'Use an idle model')
  await card.locator('.primary').click()
  let pages=await attach(p=>p.url.startsWith(base+'/emu/'))
  const emu=pages.find(p=>p.url().startsWith(base+'/emu/'))
  await emu.locator('.lcd').waitFor()
  await model(pages.find(root)).locator('.stop').waitFor()
  const id=await emu.evaluate(()=>new URLSearchParams(location.hash.slice(2)).get('id'))
  assert.ok(id)
  assert.ok(await emu.evaluate(()=>window.opener?.location.origin===location.origin))
  console.log('PASS model launch, LCD and opener',await emu.title())
  await emu.mouse.click(5,5,{button:'right'})
  await emu.locator('.menu button').last().click()
  pages=await attach(p=>p.url.startsWith(base+'/debugger/'))
  const debug=pages.find(p=>p.url().startsWith(base+'/debugger/'))
  await debug.locator('#tab-hardware').click()
  await debug.locator('#panel-hardware button').nth(1).click()
  pages=await attach(p=>p.title.endsWith(' · LCD'))
  const lcd=await until(async()=>{
    for(const p of pages)if((await p.title()).endsWith(' · LCD'))return p
  },'LCD popup')
  await lcd.locator('canvas').waitFor()
  const lcdCanvas=()=>lcd.locator('canvas').evaluate(c=>c.toDataURL())
  const live=pages.find(p=>p.url().startsWith(base+'/debugger/'))
  await until(async()=> (await lcdCanvas())===await live.locator('#panel-hardware canvas').evaluate(c=>c.toDataURL()),'LCD mirror frame')
  console.log('PASS debugger and LCD popup')
  await pages.find(p=>p.url().startsWith(base+'/emu/')).evaluate(()=>window.close())
  await until(async()=> (await targets()).filter(t=>t.type==='page').length===1,'close child windows')
  await until(async()=>!(await list()).some(i=>i.id===id),'stop worker')
  await until(async()=>!(await model(pages.find(root)).locator('.stop').count()),'refresh launcher')
  console.log('PASS window and instance lifecycle')
} finally {
  await browser?.close()
}
