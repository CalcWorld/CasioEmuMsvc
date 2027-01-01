import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
const noModels=page=>page.getByText('No models found. Check the models folder.',{exact:true})
const retry=page=>page.getByText('Cannot reach the server. Retrying…',{exact:true})
try {
  const page=await browser.newPage({locale:'en-US'})
  page.setDefaultTimeout(7000)
  await page.route('**/api/startup',route=>route.fulfill({status:204}))
  await page.route('**/api/local/models/*/panel?*',route=>route.fulfill({status:204}))
  let reads=0,state='running',finishPoll
  const pollGate=new Promise(resolve=>{finishPoll=resolve})
  await page.route('**/api/local/models',async route=>{
    const read=++reads
    if(read===1) await new Promise(resolve=>setTimeout(resolve,3100))
    if(read===2) await pollGate
    await route.fulfill({json:{models:[{id:'1',folder:'A',name:'A',width:750,height:1270,
      hardware:4,family:'CWX',familyOrder:19,real:true,state,source:[0,0,750,1270],panelRevision:'1'}]}})
  })
  await page.route('**/api/instances/1',route=>{
    state='off'
    return route.fulfill({status:204})
  })
  await page.context().route('**/emu/**',route=>route.fulfill({contentType:'text/html',body:'emulator'}))
  const button=name=>page.getByRole('button',{name,exact:true})
  const firstRequest=page.waitForRequest('**/api/local/models')
  await page.goto(base)
  await firstRequest
  assert.equal(await noModels(page).count(),0,'empty hint appeared before the first catalog response')
  await button('Enter').waitFor()
  assert.equal(reads,1,'poll overlapped the first catalog request')
  await page.waitForRequest('**/api/local/models')
  assert.ok(await button('Enter').isVisible(),'poll hid the loaded catalog')
  assert.equal(await noModels(page).count(),0,'poll briefly showed an empty catalog')
  const pollResponse=page.waitForResponse('**/api/local/models')
  finishPoll()
  await pollResponse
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
  console.log('PASS slow catalog with no empty flash, retained models during polling, and popup lifecycle')

  for(const status of [200,503]){
    const initial=await browser.newPage({locale:'en-US'})
    initial.setDefaultTimeout(7000)
    await initial.route('**/api/startup',route=>route.fulfill({status:204}))
    let finish
    const pending=new Promise(resolve=>{finish=resolve})
    await initial.route('**/api/local/models',async route=>{
      await pending
      await route.fulfill({status,json:status===200?{models:[],selected:''}:{error:'unavailable'}})
    })
    const request=initial.waitForRequest('**/api/local/models')
    await initial.goto(base)
    await request
    assert.equal(await noModels(initial).count(),0)
    assert.equal(await retry(initial).count(),0)
    finish()
    const [expected,absent]=status===200?[noModels,retry]:[retry,noModels]
    await expected(initial).waitFor()
    assert.equal(await absent(initial).count(),0)
    await initial.close()
    console.log('PASS initial catalog response',status,status===200?'shows genuine empty result':'shows existing retry message')
  }
} finally {await browser.close()}
