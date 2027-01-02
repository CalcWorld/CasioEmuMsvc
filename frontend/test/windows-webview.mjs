// Attach to a fresh desktop launcher with WebView2 remote debugging enabled for this test only.
import {execFileSync,spawn} from 'node:child_process'
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {setTimeout as delay} from 'node:timers/promises'
const {chromium}=createRequire(import.meta.url)('playwright')
const base='https://casioemu.invalid'
// --launcher-exit additionally closes the disposable test application.
const launcherExit=process.argv.includes('--launcher-exit')
const [folder,second]=process.argv.slice(2).filter(arg=>!['--direct','--launcher-exit'].includes(arg))
assert.ok(folder && process.env.WEBVIEW_CDP,'Specify WEBVIEW_CDP and a local model folder')
// Address exactly the test host's HWND by title and class, never the foreground app.
function native(title,action) {
  return Number(execFileSync('python',['-c',`
import ctypes as c,sys
u=c.windll.user32
h=u.FindWindowW("CasioEmu.WebView",sys.argv[1])
assert h
if sys.argv[2]=="pid":
    pid=c.c_ulong()
    u.GetWindowThreadProcessId(h,c.byref(pid))
    print(pid.value)
    sys.exit()
if sys.argv[2]=="height":
    from ctypes.wintypes import RECT
    u.SetProcessDpiAwarenessContext(c.c_void_p(-4))
    r=RECT()
    assert u.GetWindowRect(h,c.byref(r))
    print(r.bottom-r.top)
    sys.exit()
if sys.argv[2]=="minimize": u.ShowWindow(h,6)
if sys.argv[2]=="close": u.PostMessageW(h,16,0,0)
print(u.IsIconic(h))
`,title,action],{encoding:'utf8'}))
}
let browser,appExited=false
// Hold a handle to the actual identified test host before confirming its
// close. This distinguishes a clean process exit from just hiding windows.
async function watchHostExit(pid){
  const observer=spawn('python',['-u','-c',`
import ctypes as c,sys
k=c.windll.kernel32
k.OpenProcess.restype=c.c_void_p
handle=c.c_void_p(k.OpenProcess(0x00100000|0x1000,False,int(sys.argv[1])))
assert handle.value
try:
    print("READY",flush=True)
    assert k.WaitForSingleObject(handle,20000)==0,"host remained alive"
    code=c.c_ulong()
    assert k.GetExitCodeProcess(handle,c.byref(code))
    assert code.value==0,code.value
finally:
    k.CloseHandle(handle)
`,String(pid)],{stdio:['ignore','pipe','pipe']})
  let output='',errors=''
  observer.stdout.on('data',data=>output+=data)
  observer.stderr.on('data',data=>errors+=data)
  const done=new Promise(resolve=>{
    observer.once('error',error=>resolve({error}))
    observer.once('close',(code,signal)=>resolve({code,signal}))
  })
  await until(()=>output.includes('READY'),'could not observe the test host process')
  return async()=>{
    const result=await done
    assert.equal(result.code,0,errors||String(result.error||result.signal||''))
  }
}
// Newly created native controllers appear in the target list before Playwright
// knows about them. Reattach after creation to pick up each WebView2 page.
const targets=async()=> (await fetch(process.env.WEBVIEW_CDP+'/json/list')).json()
async function attach(match) {
  const target=await until(async()=> (await targets()).find(match),'missing WebView2 target')
  await browser?.close()
  browser=await chromium.connectOverCDP(process.env.WEBVIEW_CDP)
  const context=browser.contexts()[0]
  context.setDefaultTimeout(8000)
  // WebView2 can publish the destination before CDP sees the first commit.
  if(target.url===base+'/')
    await until(()=>context.pages().some(p=>p.url()===base+'/'),'launcher commit')
  const pages=context.pages()
  const home=pages.find(p=>p.url()===base+'/')
  if(home){
    // A cached or remote update can arrive after the initial notices.
    const notice=home.locator('dialog.startup-dialog[open]')
    await home.addLocatorHandler(notice,()=>notice.evaluate(dialog=>dialog.close()),{noWaitAfter:true})
  }
  return pages
}
async function until(check,label) {
  for(let n=0;n<100;n++){
    const value=await check()
    if(value)return value
    await delay(100)
  }
  throw new Error(label)
}
// Uses the actual WebView IPC interface, not a loopback HTTP test endpoint.
let requestId=0xff000000
const list=page=>page.evaluate(id=>new Promise((resolve,reject)=>{
  const host=window.chrome.webview
  let data=''
  const timer=setTimeout(()=>{host.removeEventListener('message',receive);reject(Error('IPC catalogue timed out'))},5000)
  function finish(){clearTimeout(timer);host.removeEventListener('message',receive)}
  function receive({data:msg}){
    if(msg.id!==id)return
    if(msg.type==='reply'){
      if(msg.status!==200){finish();reject(Error('IPC status '+msg.status));return}
      host.postMessage(JSON.stringify({type:'pull',id}))
    }else if(msg.type==='chunk'){
      data+=atob(msg.payload)
      finish()
      resolve(JSON.parse(new TextDecoder().decode(Uint8Array.from(data,char=>char.charCodeAt(0)))).instances)
    }
  }
  host.addEventListener('message',receive)
  host.postMessage(JSON.stringify({type:'request',id,path:'/api/instances',method:'GET',length:0}))
}),++requestId)
try{
  const root=p=>p.url()===base+'/'
  // With an explicit model argument the launcher is created on first use.
  const direct=t=>t.url.startsWith(base+'/emu/')
  const testDirect=process.argv.includes('--direct')
  if(testDirect){
    const device=(await attach(direct)).find(p=>p.url().startsWith(base+'/emu/'))
    await device.locator('.keypad').waitFor()
    assert.equal((await targets()).some(t=>t.url===base+'/'),false)
    await device.locator('.device-menu').click()
    await device.locator('.menu a').click()
  }
  const launcher=(await attach(p=>p.url===base+'/')).find(root)
  if(testDirect){
    const running=launcher.locator('.cards article').filter({has:launcher.locator('.folder').getByText(folder,{exact:true})})
    await running.locator('.stop').waitFor()
    const session=await launcher.context().newCDPSession(launcher)
    const {entries,currentIndex}=await session.send('Page.getNavigationHistory')
    await session.detach()
    assert.notEqual(entries[currentIndex].transitionType,'link','launcher must use host navigation')
    assert.equal(await launcher.evaluate(()=>window.opener===null),true)
    assert.equal((await list(launcher)).length,1)
    await running.locator('.stop').click()
    await until(async()=>!(await targets()).some(direct)&&!(await list(launcher)).length,'stop direct model')
    console.log('PASS direct launch, first model-list navigation and instance reuse')
  }
  assert.deepEqual(await list(launcher),[],'Use an idle test service')
  const statuses=await launcher.evaluate(async()=>{
    const host=window.chrome.webview
    const send=msg=>host.postMessage(JSON.stringify(msg))
    const ids=Array.from({length:8},(_,i)=>0xfe000000+i)
    function reply(msg){
      return new Promise((resolve,reject)=>{
        const timer=setTimeout(()=>reject(Error('Missing IPC reply')),3000)
        function receive({data}){
          if(data.id!==msg.id)return
          clearTimeout(timer)
          host.removeEventListener('message',receive)
          resolve(data)
        }
        host.addEventListener('message',receive)
        send(msg)
      })
    }
    const request={type:'request',method:'POST',path:'/api/service/restart'}
    const restart=await reply({...request,id:ids[0]+10,length:0})
    send({type:'cancel',id:restart.id})
    try {
      // Reserve the document quota with unfinished uploads.
      await Promise.all(ids.map(id=>reply({...request,id,length:1})))
      const busy=await reply({type:'authorize',id:ids[0]+8,url:'https://example.invalid/'})
      const full=await reply({...request,id:ids[0]+9,length:0})
      return [restart.status,busy.status,full.status]
    } finally {
      for(const id of ids)send({type:'cancel',id})
    }
  })
  assert.deepEqual(statuses,[404,503,503])
  console.log('PASS IPC quota, busy authorization and desktop restart exclusion')
  const model=(page,name=folder)=>page.locator('article').filter({has:page.locator('.folder').getByText(name,{exact:true})})
  await launcher.locator('.folder').first().waitFor()
  const card=model(launcher)
  await card.waitFor()
  await card.locator('.model-options').click()
  await card.locator('[data-shortcut]').click()
  const shortcut=launcher.locator('.shortcut-dialog[open]')
  const name=shortcut.locator('[name=shortcutName]')
  assert.equal(await name.inputValue(),await card.locator('.info b').innerText())
  await name.fill('../invalid')
  await shortcut.locator('[type=submit]').click()
  await shortcut.locator('[role=alert]').waitFor()
  await launcher.keyboard.press('Escape')
  await shortcut.waitFor({state:'hidden'})
  console.log('PASS native shortcut options and invalid name rejection')
  assert.equal(await card.locator('.stop').count(),0,'Use an idle model')
  await card.locator('.primary').click()
  let pages=await attach(p=>p.url.startsWith(base+'/emu/'))
  const emu=pages.find(p=>p.url().startsWith(base+'/emu/'))
  await emu.locator('.lcd').waitFor()
  await model(pages.find(root)).locator('.stop').waitFor()
  const id=await emu.evaluate(()=>new URLSearchParams(location.hash.slice(2)).get('id'))
  assert.ok(id)
  assert.ok(await emu.evaluate(()=>window.opener?.location.origin===location.origin))
  // The host-driven first document must preserve the precise attempt/hash and
  // WindowProxy: the launcher only records a ready model after accepting its
  // original popup's postMessage. Then ordinary reload must still load in-place.
  const launchHome=pages.find(root)
  await until(()=>launchHome.evaluate(id=>JSON.parse(localStorage.getItem('recentModels')||'[]').includes(id),id),'popup launch result')
  await until(()=>emu.evaluate(()=>!new URLSearchParams(location.hash.slice(2)).has('attempt')),'popup launch settled')
  await emu.reload({waitUntil:'domcontentloaded'})
  await emu.locator('.lcd').waitFor()
  assert.equal(await emu.evaluate(()=>new URLSearchParams(location.hash.slice(2)).get('id')),id)
  assert.ok(await emu.evaluate(()=>window.opener?.location.origin===location.origin))
  assert.deepEqual((await list(launchHome)).map(i=>i.id),[id])
  if(await emu.evaluate(()=>typeof window.chrome.webview.releaseBuffer==='function')){
    await emu.evaluate(()=>new Promise((resolve,reject)=>{
      const timer=setTimeout(()=>reject(Error('No shared packet')),5000)
      const host=window.chrome.webview
      function check({data}){
        if(data.type!=='packet'||!data.length||data.payload)return
        clearTimeout(timer)
        host.removeEventListener('message',check)
        resolve()
      }
      host.addEventListener('message',check)
      document.dispatchEvent(new Event('visibilitychange'))
    }))
    console.log('PASS shared packet transport')
  }
  console.log('PASS model launch, LCD and opener',await emu.title())
  const home=pages.find(root)
  // Use the launcher's idle stream to exercise the generic native retry path.
  const retry=await home.evaluate(instance=>new Promise((resolve,reject)=>{
    const host=window.chrome.webview,id=0xfe000020
    const send=(type,extra={})=>host.postMessage(JSON.stringify({type,id,...extra}))
    const timer=setTimeout(()=>reject(Error('No packet retry')),5000)
    let length=0
    function receive({data}){
      if(data.id!==id || data.type!=='packet')return
      if(data.binary && !length){
        length=data.length
        send('fallback')
        return
      }
      clearTimeout(timer)
      host.removeEventListener('message',receive)
      send('close')
      resolve({length,payload:data.payload})
    }
    host.addEventListener('message',receive)
    send('open',{instance,binary:true})
  }),id)
  const bytes=Buffer.from(retry.payload,'base64')
  assert.ok(retry.length>0 && bytes.length===retry.length)
  const {decode}=await import('@msgpack/msgpack')
  assert.equal(decode(bytes)[0],'model')
  console.log('PASS native binary fallback preserves the model packet')
  const emuTitle=await emu.title()
  assert.equal(native(emuTitle,'minimize'),1)
  await model(home).locator('.primary').click()
  await until(()=>!native(emuTitle,'check'),'restore minimized emulator')
  await model(home).locator('.model-options').click()
  await model(home).locator('[data-editor-open]').click()
  const field=home.locator('input:visible').first()
  const originalValue=await field.inputValue()
  await field.click()
  await field.press('End')
  await field.press('a')
  const changed=await field.inputValue()
  native(await home.title(),'close')
  const exit=home.locator('.close-dialog[open]')
  await exit.locator('p').waitFor()
  await exit.locator('button').first().click()
  await emu.locator('.device-menu').click()
  await emu.locator('.menu a').click()
  await delay(500)
  assert.equal((await targets()).filter(t=>t.type==='page' && new URL(t.url).pathname==='/').length,1)
  assert.equal(await field.inputValue(),changed)
  await field.fill(originalValue)
  await home.goBack()
  await model(home).locator('.stop').waitFor()
  console.log('PASS cancelled native close and single launcher during editing')
  await emu.locator('.device-menu').click()
  await emu.locator('.menu button').last().click()
  pages=await attach(p=>p.url.startsWith(base+'/debugger/'))
  const debug=pages.find(p=>p.url().startsWith(base+'/debugger/'))
  await debug.locator('#tab-hardware').click()
  assert.ok(await debug.evaluate(()=>window.opener?.location.pathname==='/emu/' &&
    new URLSearchParams(window.opener.location.hash.slice(2)).get('id')===new URLSearchParams(location.hash.slice(2)).get('id')))
  await until(()=>debug.evaluate(()=>!document.hidden),'new debugger should be visible')
  const debugTitle=await debug.title()
  const height=native(debugTitle,'height')
  assert.equal(height,native(emuTitle,'height'),'Debugger and emulator should fill the same work area')
  console.log('PASS matching native window heights',height)
  assert.equal(native(debugTitle,'minimize'),1)
  const host=pages.find(p=>p.url().startsWith(base+'/emu/'))
  await host.locator('.device-menu').click()
  await host.locator('.menu button').last().click()
  await until(()=>!native(debugTitle,'check'),'restore minimized debugger')
  assert.equal((await targets()).filter(t=>t.url.startsWith(base+'/debugger/')).length,1)
  await until(()=>debug.evaluate(()=>!document.hidden),'restored debugger should be visible')
  console.log('PASS debugger restore')
  await debug.locator('#panel-hardware button').nth(1).click()
  pages=await attach(p=>p.title.endsWith(' · LCD'))
  const lcd=await until(async()=>{
    for(const p of pages)if((await p.title()).endsWith(' · LCD'))return p
  },'LCD popup')
  await lcd.locator('canvas').waitFor()
  assert.equal(await lcd.evaluate(()=>location.href),'about:blank')
  const lcdCanvas=()=>lcd.locator('canvas').evaluate(c=>c.toDataURL())
  const live=pages.find(p=>p.url().startsWith(base+'/debugger/'))
  await until(async()=> (await lcdCanvas())===await live.locator('#panel-hardware canvas').evaluate(c=>c.toDataURL()),'LCD mirror frame')
  const lcdTitle=await lcd.title()
  assert.equal(native(lcdTitle,'minimize'),1)
  await live.locator('#panel-hardware button').nth(1).click()
  await until(()=>!native(lcdTitle,'check'),'restore minimized LCD')
  console.log('PASS debugger and LCD popup')
  const launcherPage=pages.find(root)
  await launcherPage.locator('nav button').last().click()
  const stopOnClose=launcherPage.locator('.settings [role=switch]').last()
  const previous=await stopOnClose.isChecked()
  await stopOnClose.uncheck()
  await launcherPage.locator('nav button').nth(1).click()
  await pages.find(p=>p.url().startsWith(base+'/emu/')).evaluate(()=>window.close())
  await until(async()=> (await targets()).filter(t=>t.type==='page').length===1,'close child windows')
  assert.ok((await list(launcherPage)).some(i=>i.id===id&&i.state==='running'))
  if(second){
    assert.notEqual(second,folder)
    const emulator=t=>t.url.startsWith(base+'/emu/')
    const instance=url=>url.startsWith(base+'/emu/') ? new URLSearchParams(new URL(url).hash.slice(2)).get('id') : null
    await model(launcherPage,second).locator('.primary').click()
    pages=await attach(emulator)
    const other=pages.find(p=>instance(p.url()))
    await other.locator('.lcd').waitFor()
    const otherId=instance(other.url())
    assert.ok(otherId && otherId!==id)
    for(let cycle=0;cycle<3;cycle++){
      await model(pages.find(root)).locator('.primary').click()
      pages=await attach(t=>instance(t.url)===id)
      const first=pages.find(p=>instance(p.url())===id)
      await first.locator('.lcd').waitFor()
      assert.equal((await targets()).filter(emulator).length,2)
      await first.evaluate(()=>window.close())
      await until(async()=> (await targets()).filter(emulator).length===1,'close one emulator')
      assert.equal(instance((await targets()).find(emulator).url),otherId)
      const running=(await list(pages.find(root))).filter(i=>i.state==='running').map(i=>i.id)
      assert.deepEqual(running.sort(),[id,otherId].sort())
    }
    await model(pages.find(root),second).locator('.stop').click()
    await until(async()=>!(await targets()).some(emulator),'stop second emulator')
    await until(async()=>!(await list(pages.find(root))).some(i=>i.id===otherId),'stop second worker')
    console.log('PASS two instances, three reopen cycles and independent stop')
  }
  await model(pages.find(root)).locator('.primary').click()
  pages=await attach(p=>p.url.startsWith(base+'/emu/'))
  const reopened=pages.find(p=>p.url().startsWith(base+'/emu/'))
  await reopened.locator('.lcd').waitFor()
  const settingsHome=pages.find(root)
  await settingsHome.locator('nav button').last().click()
  const toggle=settingsHome.locator('.settings [role=switch]').last()
  try {
    await toggle.check()
    await reopened.waitForFunction(()=>localStorage.getItem('casioemu.stopOnClose')==='true')
    await delay(200)
    const stop=reopened.locator('.close-dialog[open]')
    await reopened.locator('.device-bar button').first().click()
    await stop.locator('button').first().click()
    assert.ok((await list(settingsHome)).some(i=>i.id===id))
    native(await reopened.title(),'close')
    await stop.locator('.primary').click({noWaitAfter:true})
    await until(async()=>!(await list(settingsHome)).some(i=>i.id===id),'stop worker')
  } finally {
    await toggle.setChecked(previous)
    await settingsHome.locator('nav button').nth(1).click()
  }
  await until(async()=>!(await model(pages.find(root)).locator('.stop').count()),'refresh launcher')
  console.log('PASS window and instance lifecycle')
  if(launcherExit){
    // The preceding lifecycle checks leave the disposable host idle. Keep
    // actual emulator windows alive while cancelling and confirming exit.
    await model(pages.find(root)).locator('.primary').click()
    pages=await attach(direct)
    await pages.find(p=>p.url().startsWith(base+'/emu/')).locator('.lcd').waitFor()
    if(second){
      await model(pages.find(root),second).locator('.primary').click()
      await until(async()=> (await targets()).filter(direct).length===2,'two emulator windows before launcher exit')
      pages=await attach(direct)
      for(const emu of pages.filter(p=>p.url().startsWith(base+'/emu/')))await emu.locator('.lcd').waitFor()
    }
    const home=pages.find(root),title=await home.title(),pid=native(title,'pid')
    const running=(await list(home)).map(i=>i.id).sort()
    assert.equal(running.length,second?2:1)
    native(title,'close')
    const confirm=home.locator('.close-dialog[open]')
    await confirm.locator('button:not(.primary)').click()
    await until(async()=>!(await confirm.count()),'cancelled launcher dialog')
    assert.deepEqual((await list(home)).map(i=>i.id).sort(),running)
    native(title,'close')
    await confirm.locator('.primary').waitFor()
    const exited=await watchHostExit(pid)
    await confirm.locator('.primary').click({noWaitAfter:true})
    await exited()
    appExited=true
    console.log('PASS native launcher cancel keeps workers, confirmed launcher close exits the test host')
  }
} finally {
  if(appExited)await browser?.close().catch(()=>{})
  else await browser?.close()
}
