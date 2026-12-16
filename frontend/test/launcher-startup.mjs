import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
const api='https://api.github.com/repos/telecomadm1145/CasioEmuMsvc/releases?per_page=1'
const latest='stable-20261105000000-9f214ed'
const remote=[{tag_name:latest,name:'Fixture release',body:'<b>Literal release notes</b>',html_url:'https://invalid.example/'}]
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
async function setup(w=1440) {
  const context=await browser.newContext({locale:'en-US',timezoneId:'Asia/Shanghai',viewport:{width:w,height:900}})
  let requests=0, payload=remote, fail=false, current=false, sameTag=false
  await context.route(api,route=>{
    ++requests
    return fail?route.abort():route.fulfill({json:payload})
  })
  await context.route('**/api/startup',async route=>{
    const reply=await route.fetch(), result=await reply.json()
    assert.ok(result.notice.includes('Copyright') && result.licenses.includes('GNU GENERAL PUBLIC LICENSE'))
    await route.fulfill({response:reply,json:{...result,commit:current?'9f214ed':'1111111',tag:sameTag?latest:'html-frontend'}})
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
    malformed:()=>{payload=[{tag_name:'https://invalid.example'}]},current:()=>{current=true},sameTag:()=>{sameTag=true}}
}
try {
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
    assert.equal(c.requests(),1)
    await c.page.clock.fastForward(20*60*1000)
    await c.go();await c.license();await c.close();await c.update()
    assert.equal(c.requests(),1)
    await c.page.clock.fastForward(61*60*1000)
    await c.go();await c.license();await c.close();await c.update()
    assert.equal(c.requests(),2)
    await c.context.close()
    console.log('PASS launcher dialogs',width,'license replay/checkbox/day rollover, update sequencing, today dismissal, cache and official link')
  }
  for(const kind of ['current','sameTag','malformed','fail']){
    const c=await setup()
    c[kind]();await c.go();await c.license();await c.close()
    await c.page.waitForTimeout(200)
    assert.equal(await c.dialog.isVisible(),false)
    await c.page.getByRole('button',{name:'Rescan models'}).click()
    assert.equal(c.requests(),1)
    await c.context.close()
    console.log('PASS silent update result:',kind)
  }
}finally{await browser.close()}
