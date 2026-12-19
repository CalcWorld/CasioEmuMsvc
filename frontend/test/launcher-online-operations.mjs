// The launcher UI runs in Chromium; all online service responses are synthetic.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'

const {chromium}=createRequire(import.meta.url)('playwright')
const origin=new URL(process.env.EMU_URL||'http://127.0.0.1:8796').origin
assert.ok(['127.0.0.1','localhost'].includes(new URL(origin).hostname),'Use a loopback frontend')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const rows=(id,name,instanceId=null)=>({id,name,instanceId,state:instanceId?'running':'off',
  family:'CW',real:true,width:180,height:300})
const first=rows('a','First model','10')
const other=rows('b','Other model','20')
const stateOf=(m,state=m.state)=>({id:m.instanceId,modelId:m.id,online:true,state})
const deferred=()=>{
  let resume
  const promise=new Promise(resolve=>{resume=resolve})
  return {promise,resume}
}
const gate=()=>{
  const seen=deferred(), release=deferred()
  return {seen:seen.promise,release:release.resume,hold:async()=>{seen.resume();await release.promise}}
}

async function fixture(initial) {
  const context=await browser.newContext({locale:'en-US',viewport:{width:1250,height:900}})
  const data={cached:initial,fresh:initial,active:[],signedIn:true,cacheReads:0,instanceReads:0}
  await context.route('**/*',async route=>{
    const url=new URL(route.request().url())
    if(url.origin!==origin) return route.abort()
    const json=value=>route.fulfill({json:value,headers:{'Cache-Control':'no-store'}})
    switch(url.pathname) {
      case '/api/startup':
      case '/api/startup/update': return route.fulfill({status:204})
      case '/api/local/models': return json({onlineModels:true,models:[]})
      case '/api/online/status': return json({signedIn:data.signedIn,address:'http://127.0.0.1:8788'})
      case '/api/online/logout':
        await data.logout.hold()
        data.signedIn=false
        data.cached=data.fresh=[]
        return route.fulfill({status:204})
      case '/api/online/models': {
        ++data.cacheReads
        const models=data.cached
        const hold=data.holdCached
        data.holdCached=undefined
        if(hold) await hold.hold()
        return json({models})
      }
      case '/api/online/refresh': {
        const hold=data.holdRefresh
        data.holdRefresh=undefined
        if(hold) await hold.hold()
        return json({models:data.fresh})
      }
      case '/api/instances': {
        ++data.instanceReads
        const instances=data.active
        if(data.holdInstances) await data.holdInstances.hold()
        return json({instances})
      }
      case '/emu/': return route.fulfill({contentType:'text/html',body:'<!doctype html><title>Test worker</title>'})
      default:
        if(url.pathname.startsWith('/api/instances/') && route.request().method()==='DELETE') {
          const id=url.pathname.split('/').at(-1)
          return route.fulfill({status:await data.stop(id)})
        }
        if(url.pathname.startsWith('/api/')) throw new Error('Unexpected fixture request: '+url.pathname)
        return route.continue()
    }
  })
  const page=await context.newPage()
  page.setDefaultTimeout(5000)
  await page.clock.install()
  await page.goto(origin)
  const button=(name,scope=page)=>scope.getByRole('button',{name,exact:true})
  const card=name=>page.locator('.online-grid article').filter({has:page.getByText(name,{exact:true})})
  const response=(path,method='GET')=>page.waitForResponse(r=>new URL(r.url()).pathname===path && r.request().method()===method)
  const tick=()=>page.clock.fastForward(2600)
  const render=()=>page.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
  await button('Online models').click()
  await card(initial[0].name).waitFor()
  return {context,data,page,button,card,response,tick,render}
}

async function stopTest() {
  const {context,data,page,button,card,response,tick,render}=await fixture([first,other])
  try {
    const byName=card(first.name), otherCard=card(other.name)
    async function open(id) {
      const [popup]=await Promise.all([page.waitForEvent('popup'),button('Enter',byName).click()])
      await popup.waitForURL(u=>new URLSearchParams(u.hash.slice(2)).get('id')===id)
      return popup
    }
    async function waiting() {
      assert.deepEqual(await byName.locator('.launch-group button').allTextContents(),['Stop','Enter'])
      assert.ok(await button('Stop',byName).isDisabled(),'Stop must stay disabled after HTTP 202')
      assert.ok(await button('Enter',byName).isDisabled(),'Enter must stay disabled after HTTP 202')
      assert.ok(await button('Stop',otherCard).isEnabled())
      assert.ok(await button('Enter',otherCard).isEnabled())
      assert.doesNotMatch(await byName.innerText(),/\bStopping\b/)
    }
    data.active=[stateOf(first),stateOf(other)]
    const old=await open('10')
    const deleteGate=gate()
    data.stop=async id=>{
      assert.equal(id,'10')
      await deleteGate.hold()
      data.active=[stateOf(first,'closing'),stateOf(other)]
      // Deliberately leave a stale 'running' entry in the cached model catalogue.
      return 202
    }
    const accepted=response('/api/instances/10','DELETE')
    await button('Stop',byName).click()
    await deleteGate.seen
    await waiting()
    const cachedAfterStop=response('/api/online/models')
    deleteGate.release()
    assert.equal((await accepted).status(),202)
    await (await cachedAfterStop).finished()
    await render()
    await waiting()
    assert.equal(old.isClosed(),false)

    await page.locator('nav').getByRole('button',{name:/^Local models/}).click()
    const whileClosing=response('/api/instances')
    await tick()
    assert.equal((await (await whileClosing).json()).instances.find(x=>x.id==='10').state,'closing')
    assert.equal(old.isClosed(),false)

    // Another view launched a replacement after the old worker exited. Delay
    // the independent observation so both popup handles coexist in this view.
    const replacement={...first,instanceId:'11'}
    const exitGate=gate()
    data.holdInstances=exitGate
    data.active=[stateOf(replacement),stateOf(other)]
    data.cached=data.fresh=[replacement,other]
    await tick()
    await exitGate.seen
    await button('Online models').click()
    const current=await open('11')
    const refreshing=gate()
    data.holdRefresh=refreshing
    await button('Refresh').click()
    await refreshing.seen
    await page.locator('nav').getByRole('button',{name:/^Recent/}).click()
    const reads=data.instanceReads
    await tick()
    assert.equal(data.instanceReads,reads,'one exit observation must not overlap another')
    assert.equal(old.isClosed(),false)
    const closed=old.waitForEvent('close')
    exitGate.release()
    data.holdInstances=undefined
    await closed
    assert.equal(current.isClosed(),false,'closing old instance must not close same-model replacement')
    const refreshDone=response('/api/online/refresh','POST')
    refreshing.release()
    await (await refreshDone).finished()

    await button('Online models').click()
    await button('Stop',byName).waitFor()
    data.stop=async id=>{
      assert.equal(id,'11')
      data.active=[stateOf(other)]
      data.cached=data.fresh=[{...replacement,instanceId:null,state:'off'},other]
      return 204
    }
    const direct=response('/api/instances/11','DELETE')
    const normalClosed=current.waitForEvent('close')
    await button('Stop',byName).click()
    assert.equal((await direct).status(),204)
    await normalClosed
    await button('Launch',byName).waitFor()

    // Explicit logout owns its cleanup. An observation already on the wire
    // must not turn removal of the old catalogue into an early popup close.
    const [last]=await Promise.all([page.waitForEvent('popup'),button('Enter',otherCard).click()])
    await last.waitForURL(u=>new URLSearchParams(u.hash.slice(2)).get('id')==='20')
    data.stop=async id=>{
      assert.equal(id,'20')
      data.active=[stateOf(other,'closing')]
      return 202
    }
    const firstObservation=response('/api/instances')
    await button('Stop',otherCard).click()
    await (await firstObservation).finished()
    await render()
    const disappearing=gate()
    data.active=[]
    data.holdInstances=disappearing
    await tick()
    await disappearing.seen
    data.logout=gate()
    await button('Sign out').click()
    await data.logout.seen
    const disappearance=response('/api/instances')
    disappearing.release()
    data.holdInstances=undefined
    await (await disappearance).finished()
    await render()
    assert.equal(last.isClosed(),false)
    const logoutClosed=last.waitForEvent('close')
    data.logout.release()
    await logoutClosed
    await button('Sign in').waitFor()
    console.log('PASS online stop: delayed 202, tab switches, refresh overlap, matching popup only, 204 and logout')
  } finally { await context.close() }
}

async function refreshTest() {
  const cached=rows('cached','Cached model')
  const fresh=rows('fresh','Fresh result from manual refresh')
  const {context,data,button,card,response,tick,render}=await fixture([cached])
  try {
    const old=gate()
    data.holdCached=old
    await tick()
    await old.seen
    const refresh=gate()
    data.holdRefresh=refresh
    data.fresh=[fresh]
    await button('Refresh').click()
    await refresh.seen
    const cacheReads=data.cacheReads
    await tick()
    await tick()
    const extraReads=data.cacheReads-cacheReads
    refresh.release()
    await card(fresh.name).waitFor({timeout:1500})
    assert.equal(extraReads,0,'cached polling must not race a manual refresh')
    const oldResponse=response('/api/online/models')
    old.release()
    await (await oldResponse).finished()
    await render()
    assert.equal(await card(fresh.name).count(),1,'late cached response must not overwrite the manual result')
    data.cached=[fresh]
    const pollResumed=response('/api/online/models')
    await tick()
    await pollResumed
    console.log('PASS manual refresh beats a prior cached read, holds across poll ticks, then polling resumes')
  } finally { await context.close() }
}

async function refreshDuringStopTest() {
  const {context,data,button,card}=await fixture([first,other])
  try {
    const added=rows('new','New model')
    const refresh=gate()
    data.holdRefresh=refresh
    data.fresh=[first,other,added]
    data.stop=async()=>204
    await button('Refresh').click()
    await refresh.seen
    await button('Stop',card(first.name)).click()
    await button('Launch',card(first.name)).waitFor()
    // The delayed response includes the old worker, but the native cache
    // already reflects its exit and contains the newly discovered model.
    data.cached=[rows(first.id,first.name),other,added]
    const reads=data.cacheReads
    refresh.release()
    await card(added.name).waitFor({timeout:1500})
    assert.equal(data.cacheReads,reads+1)
    assert.ok(await button('Launch',card(first.name)).isEnabled())
    assert.ok(await button('Enter',card(other.name)).isEnabled())
    console.log('PASS manual refresh during stop shows new models without reviving the exited instance')
  } finally { await context.close() }
}

try {
  const tests={stop:stopTest,refresh:refreshTest,refreshDuringStop:refreshDuringStopTest}
  for(const name of process.argv.slice(2).length?process.argv.slice(2):Object.keys(tests)) await tests[name]()
} finally { await browser.close() }
