import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const base=process.env.EMU_URL||'http://127.0.0.1:8796'
try {
  const page=await browser.newPage({locale:'en-US'})
  page.setDefaultTimeout(10000)
  await page.addInitScript(()=>{
    window.openCalls=[]
    const open=window.open.bind(window)
    window.open=(url,name,features)=>{
      window.openCalls.push({url,features})
      return open(url,name,features)
    }
  })
  let signedIn=false, launchGate, localState='running', modelTransfer
  const model={name:'Example',family:'CWX',familyOrder:19,width:750,height:1270,state:'running'}
  await page.route('**/api/startup',route=>route.fulfill({status:204}))
  await page.route('**/api/local/models',route=>route.fulfill({json:{
    models:[{...model,id:'1',state:localState,checksum:{status:'unchecked',actual:null},folder:'demo',hardware:4,real:true,source:[0,0,750,1270],panelRevision:'1'},
      {...model,id:'9',checksum:{status:'unsupported',actual:null},name:'fx-1',state:'off',folder:'other',hardware:4,real:true,source:[0,0,750,1270],panelRevision:'1'}],
    onlineModels:true, modelTransfer
  }}))
  await page.route('**/api/local/models/*/panel?*',route=>route.fulfill({status:204}))
  await page.route('**/api/online/status',route=>route.fulfill({json:{signedIn,address:'http://127.0.0.1:8788'}}))
  let active=false
  const demo={id:'3',name:'Demo',family:'CW',real:true}
  const listing=()=>[{...model,id:'remote',instanceId:'2',family:'ES',real:false},
    {...demo,state:active?'running':'off',instanceId:active?'4':null}].reverse()
  for(const op of ['refresh','models'])
    await page.route('**/api/online/'+op,route=>route.fulfill({json:{models:listing()}}))
  await page.route('**/api/online/launch',async route=>{
    assert.equal(route.request().postData(),'3')
    await launchGate
    active=true
    await route.fulfill({json:{...listing()[0],width:model.width,height:model.height}})
  })
  await page.route('**/api/online/logout',route=>{
    signedIn=active=false
    return route.fulfill({status:204})
  })
  await page.context().route('**/emu/**',route=>route.fulfill({contentType:'text/html',body:'test emulator'}))
  const button=name=>page.getByRole('button',{name,exact:true})
  async function checkStopping(id) {
    let finish
    const gate=new Promise(resolve=>{finish=resolve})
    const path='**/api/instances/'+id
    await page.route(path,async route=>{
      await gate
      await route.fulfill({status:id==='1'?202:204})
    },{times:1})
    const request=page.waitForRequest(path)
    const response=page.waitForResponse(path)
    await button('Stop').click()
    await request
    const refreshed=id==='1'?page.waitForResponse('**/api/local/models'):null
    try {
      assert.ok(await button('Enter').isDisabled())
      assert.ok(await button('Stop').isDisabled())
    } finally { finish() }
    assert.equal((await response).status(),id==='1'?202:204)
    if(refreshed){
      // Even if the first refreshed catalog still shows the model running,
      // keep both original controls disabled until the catalog shows exit.
      await (await refreshed).finished()
      await page.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
      const card=page.locator('.cards article').filter({hasText:'Example'})
      assert.deepEqual(await card.locator('.launch-group button').allTextContents(),['Stop','Enter'])
      assert.ok(await button('Stop').isDisabled())
      assert.ok(await button('Enter').isDisabled())
      assert.doesNotMatch(await card.innerText(),/\bStopping\b/)
      const options=card.locator('.model-options')
      await options.click()
      const box=await card.locator('.model-menu').boundingBox()
      assert.ok(box && box.x>=0 && box.x+box.width<=page.viewportSize().width)
      assert.equal(await card.locator('[data-shortcut]').count(),0)
      assert.ok(await card.getByRole('button',{name:'Edit',exact:true}).isEnabled())
      assert.ok(await card.getByRole('button',{name:'Export',exact:true}).isEnabled())
      await page.keyboard.press('Escape')
      assert.equal(await options.getAttribute('aria-expanded'),'false')
      assert.ok(await button('Launch').isEnabled())
      localState='off'
      await card.locator('.launch-group button:enabled').filter({hasText:'Launch'}).waitFor()
      assert.equal(await card.getByRole('button',{name:'Stop',exact:true}).count(),0)
      localState='running'
    }
    await page.getByRole('button',{name:'Enter',exact:true,disabled:false}).waitFor()
  }
  async function hovered(el) {
    await el.hover()
    return el.evaluate(node=>{
      const s=getComputedStyle(node)
      return [s.color,s.backgroundColor,s.borderColor,s.padding,s.fontSize,s.minHeight]
    })
  }
  await page.route('**/api/instances',route=>route.fulfill({json:{instances:[]}}))
  const plugin={id:'ExamplePlugin',scope:'instance',enabled:true,settings:{hex:true},schema:{hex:{type:'boolean'}}}
  await page.route('**/api/plugins',route=>route.fulfill({json:[plugin]}))
  await page.route('**/api/plugins/ExamplePlugin',route=>{
    Object.assign(plugin,route.request().postDataJSON())
    return route.fulfill({status:204})
  })
  for(const width of [1366,375]){
    await page.setViewportSize({width,height:900})
    await page.goto(base)
    await button('Enter').waitFor()
    // The HTTP/browser fallback must expose all three import choices, and
    // each must open its own real HTML file chooser instead of only a menu.
    for(const [name,selector,multiple] of [
      ['Import package','input[accept=".package"]',false],
      ['Import model folder','input[webkitdirectory]',true],
      ['Import model files','input[type=file][multiple]:not([webkitdirectory])',true]
    ]){
      await page.locator('button.package-picker:enabled').click()
      const menu=page.locator('button.package-picker[aria-expanded=true] + .model-menu')
      assert.deepEqual(await menu.locator('button').allTextContents(),['Import package','Import model folder','Import model files'])
      const [picker]=await Promise.all([page.waitForEvent('filechooser'),menu.getByRole('button',{name,exact:true}).click()])
      assert.equal(await picker.element().evaluate((e,s)=>e.matches(s),selector),true)
      assert.equal(picker.isMultiple(),multiple)
      // Playwright intercepts the chooser; do not select model files here.
      // A directory chooser cannot be cleared with setFiles([]).
      await page.locator('button.package-picker[aria-expanded=false]').waitFor()
    }
    assert.deepEqual(await page.locator('nav button').evaluateAll(items=>items.map(b=>b.firstChild.textContent.trim())),['Recent','Local models','Online models','Plugins','System settings'])
    assert.match(await page.locator('nav .chosen').innerText(),/^Local models/)
    assert.ok(await page.locator('nav button').evaluateAll(items=>
      items.every(b=>Math.abs(b.getBoundingClientRect().top-items[0].getBoundingClientRect().top)<1 &&
        getComputedStyle(b).whiteSpace==='nowrap')),'launcher tabs remain on one row')

    const navTop=()=>page.locator('nav').evaluate(node=>node.offsetTop)
    const top=await navTop()
    await button('Plugins').click()
    const pluginCard=page.locator('.plugin-manager article')
    await pluginCard.waitFor()
    assert.equal(await navTop(),top)
    await pluginCard.getByText('Settings').click()
    const dialog=page.getByRole('dialog')
    assert.ok(await dialog.getByText('Save').isDisabled())
    await dialog.getByRole('checkbox').click()
    await dialog.getByText('Cancel').click()
    await pluginCard.getByText('Settings').click()
    assert.equal(await dialog.getByRole('checkbox').isChecked(),plugin.settings.hex)
    await dialog.getByRole('checkbox').click()
    await dialog.getByText('Save').click()
    await page.locator('.operation-toast.success').waitFor()
    assert.match(await page.locator('.operation-toast').innerText(),/Saved/)
    assert.doesNotMatch(await pluginCard.innerText(),/Saved|next instance start/)
    await page.reload()
    await button('Enter').waitFor()
    assert.equal(await page.locator('.cards article b').first().innerText(),'Example')
    const localEnter=await hovered(button('Enter'))
    const localStop=await hovered(button('Stop'))
    await checkStopping('1')
    assert.deepEqual(localEnter.slice(0,2),['rgb(255, 255, 255)','rgb(11, 93, 81)'])
    assert.equal(await page.locator('.cards small').filter({hasText:'N/A'}).count(),2)
    const localEvent=page.waitForEvent('popup')
    await button('Launch').click()
    const local=await localEvent
    assert.ok(await button('Launch').isDisabled())
    const expected=await page.evaluate(()=>{
      const h=Math.min(890,screen.availHeight-100,Math.floor(screen.availWidth*1270/750))
      return 'popup,width='+Math.round(h*750/1270)+',height='+h+',left='+(screen.availLeft??0)+',top='+(screen.availTop??0)
    })
    assert.equal(await page.evaluate(()=>window.openCalls[0].features),expected)
    await local.close()
    signedIn=false
    await button('Online models').click()
    await page.waitForSelector('.online-address button.primary:enabled')
    assert.deepEqual((await hovered(button('Sign in'))).slice(0,3),localEnter.slice(0,3))
    assert.equal(await button('Save').evaluate(el=>getComputedStyle(el).cursor),'default')
    assert.equal(await page.locator('.online-grid article').count(),0)
    signedIn=true
    await button('Refresh').click()
    await button('Enter').waitFor()
    assert.deepEqual(await page.locator('.online-grid .launch-group button').allTextContents(),['Stop','Enter'])
    assert.deepEqual(await hovered(button('Enter')),localEnter)
    assert.deepEqual(await hovered(button('Stop')),localStop)
    await checkStopping('2')
    assert.deepEqual(await hovered(button('Launch')),localEnter)
    const cards=page.locator('.online-grid article')
    assert.equal(await page.locator('.online-grid').count(),1)
    assert.deepEqual(await cards.locator('b').allTextContents(),['Example','Demo'])
    assert.deepEqual(await cards.locator('small').allTextContents(),['ES · EMU','CW · REAL'])
    assert.doesNotMatch(await cards.first().innerText(),/Running/)
    const [running,available]=await cards.evaluateAll(items=>items.map(el=>({
      top:el.getBoundingClientRect().top,background:getComputedStyle(el).backgroundColor
    })))
    assert.equal(running.background,available.background)
    assert.equal(running.top===available.top,width===1366)
    assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth))
    let finishLaunch
    launchGate=new Promise(resolve=>{finishLaunch=resolve})
    const request=page.waitForRequest('**/api/online/launch')
    const popupEvent=page.waitForEvent('popup')
    await button('Launch').click()
    await request
    assert.ok(await button('Launch').isDisabled())
    // Only the card that is starting is disabled; the already-running
    // online model's actions remain available throughout the request.
    const activeCard=cards.filter({hasText:'Example'})
    assert.ok(await activeCard.getByRole('button',{name:'Stop',exact:true}).isEnabled())
    assert.ok(await activeCard.getByRole('button',{name:'Enter',exact:true}).isEnabled())
    assert.equal(await page.evaluate(()=>window.openCalls.length),1)
    finishLaunch()
    const popup=await popupEvent
    await popup.waitForURL('**/emu/**')
    assert.equal(new URLSearchParams(new URL(popup.url()).hash.slice(2)).get('id'),'4')
    const calls=await page.evaluate(()=>window.openCalls)
    assert.equal(calls.length,2)
    assert.match(calls[1].url,/^\/emu\/#\?/)
    assert.equal(calls[1].features,expected)
    await popup.close()
    await cards.filter({hasText:'Demo'}).getByText('Enter',{exact:true}).waitFor({timeout:1200})
    assert.equal(await cards.count(),2)
    assert.equal(await button('Enter').count(),2)
    assert.equal(await button('Launch').count(),0)
    await page.locator('.online-address button').last().click()
    await button('Sign in').waitFor()
    assert.equal(await cards.count(),0)
    console.log('PASS launcher button order and hover',width)
  }
  modelTransfer=false
  await page.goto(base)
  await button('Enter').waitFor()
  assert.equal(await page.locator('button.package-picker, .launcher-tools input[type=file], .package-form, dialog[aria-labelledby=export-title]').count(),0)
  // Delete happens to share the export-dialog CSS class, but must remain
  // available independently of the package transfer setting.
  assert.equal(await page.locator('dialog[aria-labelledby=delete-title]').count(),1)
  await page.locator('.model-options').first().click()
  assert.equal(await button('Export').count(),0)
  assert.ok(await button('Rescan models').isEnabled())
  assert.equal(await button('Edit').count(),1)
  assert.ok(await button('Launch').isEnabled())
  assert.ok(await button('Online models').isEnabled())
  console.log('PASS disabled model transfer hides only local package controls')

  modelTransfer=true
  await page.goto(base)
  await page.locator('input[accept=".package"]').waitFor({state:'attached'})
  await page.locator('.model-options').last().click()
  assert.equal(await button('Export').count(),1)
  signedIn=true
  await page.addInitScript(()=>{window.open=()=>null})
  await page.goto(base)
  await button('Online models').click()
  await button('Launch').click()
  await page.waitForURL('**/emu/**')
  assert.equal(new URLSearchParams(new URL(page.url()).hash.slice(2)).get('id'),'4')
  console.log('PASS blocked popup navigates in the launcher tab')
} finally {await browser.close()}
