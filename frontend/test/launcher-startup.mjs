import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFileSync,readdirSync} from 'node:fs'
import {parseLocale} from '../packages/app/locale.ts'
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
const latest='stable-20261105000000-9f214ed'
const official='https://github.com/telecomadm1145/CasioEmuMsvc/releases/tag/'+latest
const release={tag:latest,title:'Fixture release',notes:'<b>Literal release notes</b>',url:official}
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
async function setup(w=1440) {
  const context=await browser.newContext({locale:'en-US',timezoneId:'Asia/Shanghai',viewport:{width:w,height:900}})
  let requests=0, fail=false, empty=false
  await context.route('**/api/startup/update',route=>{
    ++requests
    return fail?route.abort():empty?route.fulfill({status:204}):route.fulfill({json:release})
  })
  await context.route('**/api/startup',async route=>{
    const reply=await route.fetch(), result=await reply.json()
    assert.ok(result.notice.includes('Copyright') && result.licenses.includes('GNU GENERAL PUBLIC LICENSE'))
    await route.fulfill({response:reply,json:result})
  })
  const page=await context.newPage()
  await page.clock.install({time:new Date('2026-12-16T15:50:00Z')})
  const dialog=page.getByRole('dialog')
  const go=()=>page.goto(base)
  const license=()=>dialog.getByRole('heading',{name:'Licenses'}).waitFor()
  const close=()=>dialog.getByRole('button',{name:'Close',exact:true}).click()
  const update=()=>dialog.getByRole('heading',{name:'Update available'}).waitFor()
  const noDialog=()=>dialog.waitFor({state:'hidden'})
  return {context,page,go,dialog,license,close,update,noDialog,requests:()=>requests, fail:()=>{fail=true},
    empty:()=>{empty=true}}
}
try {
  const dir=new URL('../../CasioEmuMsvc/locales/',import.meta.url)
  const context=await browser.newContext({viewport:{width:390,height:844}})
  await context.route('**/api/startup/update',route=>route.fulfill({status:204}))
  const page=await context.newPage()
  page.setDefaultTimeout(5000)
  const dialog=page.getByRole('dialog')
  await page.goto(base)
  for(const file of readdirSync(dir).filter(name=>name.endsWith('.lc'))){
    const id=file.slice(0,-3)
    const messages=parseLocale(readFileSync(new URL(file,dir),'utf8'))
    const button=key=>dialog.getByRole('button',{name:messages[key],exact:true})
    await dialog.waitFor()
    await page.keyboard.press('Escape')
    await dialog.waitFor({state:'hidden'})
    await page.locator('nav button').last().click()
    await page.locator('.settings select[name=language]').selectOption(id)
    await page.reload()
    await dialog.getByRole('checkbox',{name:messages['CopyrightWatermark.HideToday']}).waitFor()
    await button('CopyrightWatermark.ViewLicenses').click()
    assert.match(await dialog.locator('pre').innerText(),/GNU GENERAL PUBLIC LICENSE/)
    await button('CallAnalysis.Close').click()
    await dialog.waitFor({state:'hidden'})
    await page.reload()
    console.log('PASS startup locale',id)
  }
  await context.close()
  for(const width of [1440,390]) {
    const c=await setup(width)
    await c.go(); await c.license()
    assert.equal(await c.page.locator('dialog[open]').count(),1)
    assert.equal(await c.page.evaluate(()=>document.activeElement.textContent.trim()),'Close')
    await c.page.keyboard.press('Escape'); await c.update()
    assert.equal(await c.page.evaluate(()=>document.activeElement.textContent.trim()),'Later')
    assert.equal(await c.dialog.getByText('<b>Literal release notes</b>',{exact:true}).count(),1)
    assert.equal(await c.dialog.getByRole('link').getAttribute('href'),'https://github.com/telecomadm1145/CasioEmuMsvc/releases/tag/'+latest)
    await c.dialog.getByRole('button',{name:'Later',exact:true}).click();await c.noDialog()
    await c.go();await c.license()
    await c.dialog.getByRole('checkbox').check()
    await c.dialog.getByRole('button',{name:'View licenses'}).click()
    assert.ok((await c.dialog.locator('pre').innerText()).includes('GNU GENERAL PUBLIC LICENSE'))
    await c.close();await c.update()
    await c.dialog.getByRole('button',{name:"Don't remind me again today"}).click()
    await c.go();await c.page.waitForTimeout(200);assert.equal(await c.dialog.isVisible(),false)
    await c.page.clock.fastForward(20*60*1000)
    await c.go();await c.license();await c.close();await c.update()
    await c.page.clock.fastForward(61*60*1000)
    await c.go();await c.license();await c.close();await c.update()
    await c.context.close()
    console.log('PASS launcher dialogs',width,'license replay/checkbox/day rollover, update sequencing, today dismissal and native link')
  }
  for(const kind of ['empty','fail']){
    const c=await setup()
    c[kind]();await c.go();await c.license();await c.close()
    await c.page.waitForTimeout(200)
    assert.equal(await c.dialog.isVisible(),false)
    await c.page.getByRole('button',{name:'Rescan models'}).click()
    await c.context.close()
    console.log('PASS silent update result:',kind)
  }
}finally{await browser.close()}
