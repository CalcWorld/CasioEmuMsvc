import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
try {
  const ctx=await browser.newContext({locale:'en-US'})
  ctx.setDefaultTimeout(6000)
  let updates=0
  await ctx.route('**/api/startup',route=>route.fulfill({json:{tag:'',commit:'',notice:'',licenses:''}}))
  await ctx.route('**/api/startup/update',route=>{updates++;return route.fulfill({status:204})})
  const page=await ctx.newPage()
  const settings=page.locator('.settings')
  const language=settings.locator('select[name=language]')
  const theme=settings.locator('select[name=theme]')
  const scheme=async (target,expected)=>target.waitForFunction(value=>
    getComputedStyle(document.documentElement).colorScheme===value,expected)
  async function open(){
    await page.goto(base+'/')
    await page.locator('dialog[open]').waitFor()
    await page.keyboard.press('Escape')
    await page.locator('nav button').last().click()
    await settings.waitFor()
  }
  await open()
  const guardsClose=p=>p.evaluate(()=>!window.dispatchEvent(new Event('beforeunload',{cancelable:true})))
  assert.equal(await guardsClose(page),false)
  assert.equal(updates,1)
  assert.equal(await theme.inputValue(),'system')
  const endpoint=base+'/api/settings/lcd'
  const getDisplay=async()=> (await fetch(endpoint)).json()
  const putDisplay=value=>fetch(endpoint,{method:'PUT',body:JSON.stringify(value)})
  const initial=await getDisplay()
  const ghost=settings.locator('[name=lcdGhosting]')
  const fps=settings.locator('[name=lcdFps]')
  const ready=()=>settings.locator('[name=lcdFps]:enabled').waitFor()
  const change=async action=>{
    const saved=page.waitForResponse(r=>r.url()===endpoint&&r.request().method()==='PUT')
    await action()
    assert.equal((await saved).status(),204)
    await ready()
  }
  await ready()
  const rates=await (await fetch(endpoint+'/rates')).json()
  assert.deepEqual(rates,[15,30,60,90,120,144])
  assert.deepEqual(await fps.locator('option').evaluateAll(items=>items.map(item=>Number(item.value))),rates)
  assert.equal(await settings.locator('[name=openLogs]').count(),0,'ordinary browser cannot open the server filesystem')
  const savedDiagnostics=page.waitForEvent('download')
  await settings.locator('[name=exportLogs]').click()
  const diagnosticDownload=await savedDiagnostics
  assert.equal(diagnosticDownload.suggestedFilename(),'CasioEmu-diagnostics.txt')
  const diagnostic=await readFile(await diagnosticDownload.path(),'utf8')
  assert.match(diagnostic,/^CasioEmuMsvc diagnostics\nVersion: /)
  await page.route('**/api/settings/logs/export',r=>r.fulfill({status:503,json:{error:'diagnostics-unavailable'}}),{times:1})
  await settings.locator('[name=exportLogs]').click()
  await page.locator('.operation-toast [role=alert]').filter({hasText:'Could not export diagnostic logs'}).waitFor()
  await page.locator('.operation-toast button').click()
  console.log('PASS public diagnostic download and export failure toast; no system access in browser')
  assert.equal(await ghost.isChecked(),initial.ghosting)
  assert.equal(await fps.inputValue(),String(initial.fps))
  for(const bad of [{fps:0},{...initial,fps:0},{...initial,fps:17},{...initial,fps:60.5},{...initial,fps:145},{...initial,ghosting:1},{...initial,extra:true}]){
    assert.equal((await putDisplay(bad)).status,400)
  }
  assert.deepEqual(await getDisplay(),initial)
  try {
    await change(()=>ghost.click())
    const rate=initial.fps===15?144:15
    await change(()=>fps.selectOption(String(rate)))
    assert.deepEqual(await getDisplay(),{fps:rate,ghosting:!initial.ghosting})
    await page.locator('nav button').nth(1).click()
    await page.locator('nav button').last().click()
    await ready()
    assert.equal(await ghost.isChecked(),!initial.ghosting)
    assert.equal(await fps.inputValue(),String(rate))
    await page.route('**/api/settings/lcd',r=>r.fulfill({status:500,json:{error:'internal'}}),{times:1})
    await ghost.click()
    await page.locator('.operation-toast [role=alert]').waitFor()
    assert.equal(await ghost.isChecked(),!initial.ghosting)
  } finally {
    assert.equal((await putDisplay(initial)).status,204)
  }
  console.log('PASS LCD settings, input validation, persistence and rollback')
  for(const colorScheme of ['dark','light']){
    await page.emulateMedia({colorScheme})
    await scheme(page,colorScheme)
  }
  await theme.selectOption('dark')
  await scheme(page,'dark')
  assert.equal(await settings.evaluate(el=>getComputedStyle(el).backgroundColor),'rgb(28, 38, 36)')
  assert.ok(await settings.evaluate(el=>el.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true}))))
  await settings.getByRole('switch').first().uncheck()
  await settings.getByRole('slider').press('Home')
  assert.equal(await settings.getByRole('switch').last().isChecked(),false)
  await language.selectOption('zh_CN')
  assert.equal(await page.locator('header select').count(),0)
  await open()
  assert.equal(updates,1)
  assert.equal((await page.locator('nav .chosen').textContent()).trim(),'系统设置')
  assert.equal(await settings.getByRole('switch').first().isChecked(),false)
  assert.equal(await settings.getByRole('slider').inputValue(),'0')
  assert.equal(await theme.inputValue(),'dark')
  await scheme(page,'dark')
  await page.emulateMedia({colorScheme:'dark'})
  await theme.selectOption('light')
  await scheme(page,'light')
  await theme.selectOption('system')
  await scheme(page,'dark')
  await ready()
  assert.equal(await settings.locator('select').count(),3)
  await page.setViewportSize({width:360,height:740})
  for(const id of await language.locator('option').evaluateAll(list=>list.map(o=>o.value))){
    await language.selectOption(id)
    assert.equal(await language.inputValue(),id)
    assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),id)
  }
  await settings.getByRole('switch').first().check()
  await open()
  assert.equal(updates,2)
  if(process.argv[2]){
    await language.selectOption('en_US')
    await page.locator('nav button').nth(1).click()
    const card=page.locator('article').filter({has:page.locator('.folder').getByText(process.argv[2],{exact:true})})
    assert.equal(await card.locator('.stop').count(),0)
    async function enter(){
      const popup=ctx.waitForEvent('page')
      await card.locator('.primary').click()
      const emu=await popup
      await emu.locator('.lcd').waitFor()
      await card.locator('.stop').waitFor()
      return emu
    }
    try {
      const first=await enter()
      await page.locator('nav button').last().click()
      for(const value of ['dark','light']){
        await theme.selectOption(value)
        await scheme(first,value)
      }
      await page.locator('nav button').nth(1).click()
      console.log('PASS theme overrides, system changes, persistence and live window sync')
      await first.locator('.device-menu').click()
      await first.locator('.menu button[aria-expanded]').click()
      await first.locator('.debug-bar').getByRole('button',{name:'Dock',exact:true}).click()
      await first.locator('.debug.docked').waitFor()
      const id=new URLSearchParams(new URL(first.url()).hash.slice(2)).get('id')
      const running=async()=> (await (await fetch(base+'/api/instances')).json()).instances.some(i=>i.id===id&&i.state==='running')
      assert.equal(await guardsClose(first),false)
      await first.close()
      await page.waitForTimeout(600)
      assert.ok(await running())
      const second=await enter()
      await page.locator('nav button').last().click()
      await settings.getByRole('switch').last().check()
      await second.reload()
      await second.locator('.lcd').waitFor()
      await page.waitForTimeout(600)
      assert.ok(await running())
      assert.ok(await guardsClose(second))
      await second.locator('.device-bar button').first().click()
      await second.locator('.close-dialog[open]').waitFor()
      await second.keyboard.press('Escape')
      await second.locator('.close-dialog').waitFor({state:'hidden'})
      assert.ok(await running())
      await second.close()
      await page.locator('nav button').nth(1).click()
      await card.locator('.stop').waitFor({state:'detached'})
      assert.ok(!await running())
      console.log('PASS keep on close, reopen, reload and opt-in stop')
    } finally {
      await page.locator('nav button').nth(1).click()
      if(await card.locator('.stop').count())await card.locator('.stop').click()
    }
  }
  console.log('PASS settings, persistence, startup requests and narrow layout in all locales')
} finally { await browser.close() }
