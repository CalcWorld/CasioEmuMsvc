import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
try {
  const page=await browser.newPage({locale:'en-US'})
  page.setDefaultTimeout(7000)
  await page.route('**/api/startup',route=>route.fulfill({status:204}))
  await page.route('**/api/local/models/*/panel?*',route=>route.fulfill({status:204}))
  let reads=0,state='running'
  await page.route('**/api/local/models',async route=>{
    if(++reads===1) await new Promise(resolve=>setTimeout(resolve,3100))
    await route.fulfill({json:{models:[{id:'1',folder:'A',name:'A',width:750,height:1270,
      hardware:4,real:true,state,source:[0,0,750,1270],panelRevision:'1'}]}})
  })
  await page.route('**/api/instances/1',route=>{
    state='off'
    return route.fulfill({status:204})
  })
  await page.context().route('**/emu/**',route=>route.fulfill({contentType:'text/html',body:'emulator'}))
  const button=name=>page.getByRole('button',{name,exact:true})
  await page.goto(base)
  await button('Enter').waitFor()
  assert.equal(reads,1,'poll overlapped the first catalog request')
  const popupEvent=page.waitForEvent('popup')
  await button('Enter').click()
  const popup=await popupEvent
  await popup.waitForURL('**/emu/**')
  await popup.evaluate(()=>location.hash='?id=2')
  await button('Stop').click()
  await button('Launch').waitFor()
  assert.equal(popup.isClosed(),false)
  const next=page.waitForEvent('popup')
  await button('Launch').click()
  const reopened=await next
  await reopened.waitForURL('**/emu/**')
  assert.equal(new URL(popup.url()).hash,'#?id=2')
  await reopened.close()
  await page.locator('.cards .launch-group button:enabled').waitFor()
  console.log('PASS slow catalog, popup navigation and manual close')
} finally {await browser.close()}
