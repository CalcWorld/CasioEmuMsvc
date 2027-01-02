// Run with the isolated native_server_smoke.py fixtures. Delete only our own clone.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {existsSync} from 'node:fs'
import {join} from 'node:path'

const {chromium}=createRequire(import.meta.url)('playwright')
const {EMU_URL:base,CASIOEMU_TEST_MODELS:root}=process.env
assert(root && new URL(base).hostname==='127.0.0.1')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try{
  const context=await browser.newContext({locale:'en-US'})
  context.setDefaultTimeout(9000)
  await context.route('**/api/startup/update',route=>route.fulfill({status:204}))
  await context.addInitScript(()=>{
    const d=new Date()
    localStorage.setItem('casioemu.startup.license.day',[d.getFullYear(),d.getMonth()+1,d.getDate()].map(n=>String(n).padStart(2,'0')).join('-'))
  })
  const page=await context.newPage()
  await page.goto(base)
  const card=folder=>page.locator('article').filter({has:page.locator('.folder').filter({hasText:new RegExp('^'+folder+'$')})})
  async function edit(folder){
    await card(folder).locator('.model-options').click()
    await card(folder).locator('[data-editor-open]').click()
  }
  const source='fixture-svg',folder=source+' Copy'
  await edit(source)
  const options=page.locator('#model-editor-tab-options')
  await page.locator('.form-grid input[type=text]').first().fill('unsaved')
  await options.click()
  await page.locator('.clone-model').click()
  await page.locator('.editor-dialog[open] .primary').click()
  const clone=page.locator('[aria-labelledby=clone-title][open]')
  assert.equal(await clone.locator('[name=folder]').inputValue(),folder)
  assert.notEqual(await clone.locator('[name=name]').inputValue(),'unsaved')
  await clone.locator('[name=name]').fill('Options test')
  await clone.locator('[type=submit]').click()
  await page.locator('.editor-heading h1').filter({hasText:'Options test'}).waitFor()
  const id=new URLSearchParams(new URL(page.url()).hash.slice(2)).get('edit')
  assert(id && existsSync(join(root,folder)))
  await options.click()
  await page.locator('.reload-json').click()
  await page.getByText('Reloaded from config.json',{exact:true}).waitFor()
  await page.locator('.editor-back').click()
  await edit(source)
  await options.click()
  await page.locator('.clone-model').click()
  assert.equal(await clone.locator('[name=folder]').inputValue(),folder+' 2')
  await page.keyboard.press('Escape')
  await page.locator('.editor-back').click()
  const [device]=await Promise.all([page.waitForEvent('popup'),card(folder).getByRole('button',{name:'Launch'}).click()])
  await card(folder).getByRole('button',{name:'Enter'}).waitFor()
  let stops=0,deletes=0
  await page.route('**/api/instances/'+id,async route=>{
    if(route.request().method()!=='DELETE')return route.continue()
    if(++stops===1)return route.fulfill({status:500})
    const response=await route.fetch()
    assert(response.ok())
    await route.fulfill({status:202})
  })
  await page.route('**/api/local/models/'+id,route=>{
    assert(device.isClosed())
    deletes++
    return route.continue()
  })
  await edit(folder)
  await options.click()
  const dialog=page.locator('[aria-labelledby=delete-title][open]')
  async function confirm(){
    await page.locator('.model-operations .stop').click()
    await dialog.locator('input').fill(folder)
    assert.equal(device.isClosed(),false)
    await dialog.locator('[type=submit]').click()
  }
  await confirm()
  await page.locator('.operation-toast [role=alert]').waitFor()
  assert.equal(stops,1)
  assert.equal(deletes,0)
  assert(existsSync(join(root,folder)))
  await confirm()
  await page.getByText('Model deleted',{exact:true}).waitFor()
  assert.equal(stops,2)
  assert.equal(deletes,1)
  assert(!existsSync(join(root,folder)))
  assert(!(await page.evaluate(()=>JSON.parse(localStorage.recentModels))).includes(id))
  await card(source).waitFor()
  console.log('PASS native clone, dirty confirmation, JSON reload, failed and pending stop, deletion')
}finally{await browser.close()}
