// Injected into a temporary copy of the production site by webkit_smoke.py.
// A loopback image reports checkpoints. All app operations use real native IPC.
(()=>{
  const endpoint='__REPORT_URL__'
  const requireBinary='__REQUIRE_BINARY__'==='yes'
  const launcherExit='__LAUNCHER_EXIT__'==='yes'
  const report=step=>new Promise(resolve=>{
    const img=new Image()
    img.onload=img.onerror=()=>resolve(img.naturalWidth===1)
    img.src=endpoint+encodeURIComponent(step)+'?'+Date.now()
  })
  const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms))
  async function wait(check,name){
    for(let i=0;i<180;i++){
      const result=await check()
      if(result)return result
      await delay(100)
    }
    throw Error(name)
  }
  const fail=error=>report('error '+location.pathname+' '+String(error).slice(0,300))
  window.addEventListener('error',e=>{if(e.message)void fail(e.message)})
  window.addEventListener('unhandledrejection',e=>void fail(e.reason))
  try{
    localStorage.setItem('casioemu.checkUpdates','false')
    if(launcherExit)localStorage.setItem('casioemu.stopOnClose','false')
  }catch{}
  const pendingLengths=new Map()
  let binaryPackets=0, binaryBytes=0, base64Packets=0, invalidBinary=''
  let skinRequests=0
  document.addEventListener('casio-native-request',event=>{
    try{
      const request=JSON.parse(event.detail)
      if(request.type==='request' && /\/panel(?:\?|$)/.test(request.path))skinRequests++
    }catch{/* Native window control strings are not management requests. */}
  })
  window.addEventListener('casio-native',({detail})=>{
    if(detail?.type!=='packet')return
    if(detail.binary)pendingLengths.set(detail.id,detail.length)
    else if(typeof detail.payload==='string')base64Packets++
  })
  window.addEventListener('message',e=>{
    if(e.source!==window || e.data?.type!=='casio-native-packet')return
    const {id,data}=e.data
    const length=pendingLengths.get(id)
    pendingLengths.delete(id)
    if(!(data instanceof ArrayBuffer) || !length || data.byteLength!==length)
      invalidBinary ||= `channel ${id}, expected ${length??'unannounced'}, received ${data instanceof ArrayBuffer ? data.byteLength : Object.prototype.toString.call(data)}`
    else{
      binaryPackets++
      binaryBytes+=length
    }
  })
  async function checkBinary(minimum){
    if(!requireBinary){
      if(location.pathname==='/emu/')await report(binaryPackets?'binary':'base64')
      return
    }
    await wait(()=>binaryPackets>=minimum || base64Packets || invalidBinary,'native binary packets')
    if(base64Packets || invalidBinary)throw Error(`binary packet replaced by Base64 or invalid (fallbacks: ${base64Packets}, first invalid: ${invalidBinary||'none'})`)
    await report('binary '+location.pathname+' '+binaryPackets+' packets '+binaryBytes+' bytes')
  }
  // The real OS save panel is not automated by this cross-platform
  // smoke. Check the advertised native-file capability and exercise the
  // same diagnostic source route through native management IPC; the direct
  // picker/save and Android document-provider round-trip have their own
  // acceptance cases.
  let nativeRequestId=0xffffff00
  function nativeGet(path){
    const id=++nativeRequestId
    return new Promise((resolve,reject)=>{
      let size=0,result='',timer
      const send=msg=>document.dispatchEvent(new CustomEvent('casio-native-request',{detail:JSON.stringify({id,...msg})}))
      const finish=(value,error)=>{clearTimeout(timer);window.removeEventListener('casio-native',receive);error?reject(error):resolve(value)}
      const receive=({detail})=>{
        if(detail?.id!==id)return
        if(detail.type==='reply'){
          if(detail.status!==200)return finish('',Error(path+' '+detail.status))
          size=detail.length
          if(!size)return finish('')
          send({type:'pull'})
        }else if(detail.type==='chunk'){
          result+=atob(detail.payload)
          if(result.length===size)finish(new TextDecoder().decode(Uint8Array.from(result,c=>c.charCodeAt(0))))
          else if(result.length>size)finish('',Error('invalid diagnostic length'))
          else send({type:'pull'})
        }
      }
      window.addEventListener('casio-native',receive)
      timer=setTimeout(()=>{send({type:'cancel'});finish('',Error('native management timeout'))},15000)
      send({type:'request',method:'GET',path,length:0})
    })
  }
  const find=selector=>document.querySelector(selector)
  // Separate run starts with model= and no launcher. Its first closed window
  // leaves a real worker alive; the next two worker windows and debugger
  // must all be stopped by the confirmed launcher close, not hidden.
  async function runLauncherExit(){
    const folders=['fixture-exit-direct','fixture-exit-first','fixture-exit-second']
    const catalog=async()=>JSON.parse(await nativeGet('/api/local/models')).models
    const card=folder=>[...document.querySelectorAll('article')].find(el=>el.querySelector('.folder')?.textContent.trim()===folder)
    const allRunning=async()=>{
      const models=await catalog()
      return folders.every(folder=>models.some(m=>m.folder===folder&&m.state==='running'))
    }
    if(location.pathname==='/emu/'){
      const params=new URLSearchParams(location.hash.replace(/^#\??/,'')||location.search)
      const model=await wait(async()=>(await catalog()).find(m=>m.id===params.get('id')),'exit fixture identity')
      const folder=model.folder
      if(!folders.includes(folder))throw Error('unexpected exit fixture')
      await wait(()=>!find('.connection-message')&&find('.machine img')?.naturalWidth&&find('.lcd'),'exit fixture LCD')
      await checkBinary(1)
      if(folder===folders[0]){
        // Let any incorrectly opened launcher reach its document first.
        await delay(500)
        await report('direct ready')
        await report('direct window closing')
        window.close()
        return
      }
      // A global launcher exit may not dispatch separate before-close prompts
      // to these emulators (the single launcher prompt covers the application).
      window.addEventListener('emu-before-close',()=>void fail('extra emulator close confirmation'))
      await report(folder+' ready')
      if(folder===folders[1]){
        const menu=await wait(()=>find('.device-menu:enabled'),'exit fixture device menu')
        menu.click()
        const debuggerButton=await wait(()=>find('.menu button:last-child'),'exit fixture debugger menu')
        debuggerButton.click()
      }
      return
    }
    if(location.pathname==='/debugger/'){
      await wait(()=>find('#panel-watch'),'exit fixture debugger')
      await checkBinary(1)
      await report('exit debugger ready')
      return
    }
    if(location.pathname!=='/')throw Error('unexpected exit fixture route')
    await wait(()=>find('.license-link'),'launcher startup metadata')
    const notice=find('.startup-dialog[open]')
    if(notice)notice.querySelector('button[autofocus]').click()
    await wait(()=>!find('dialog[open]'),'launcher startup notice closed')
    await wait(()=>card(folders[0])?.querySelector('.stop'),'direct worker retained after last emulator window closed')
    const initial=await catalog()
    if(initial.filter(m=>m.state==='running').length!==1||!initial.some(m=>m.folder===folders[0]&&m.state==='running'))
      throw Error('direct worker not retained or unexpected worker launched')
    await report('launcher restored with direct worker running')
    for(const folder of folders.slice(1)){
      const launch=await wait(()=>card(folder)?.querySelector('.primary:enabled'),'launch '+folder)
      launch.click()
      await wait(()=>report('await:'+folder+' ready'),folder+' visible window ready')
    }
    await wait(()=>report('await:exit debugger ready'),'debugger child ready')
    await wait(allRunning,'three active workers')
    await report('all three workers running')
    // Exercise the native close notification while this host-created launcher
    // is still script-closable. Opening the editor pushes a history entry,
    // after which WebKit rejects window.close() before notifying the host.
    if(history.length!==1)throw Error('unexpected launcher history before native close: '+history.length)
    let nativeCloseRequest
    window.addEventListener('emu-before-close',event=>{nativeCloseRequest=event},{once:true})
    window.close()
    const nativeCancel=await wait(()=>find('.close-dialog[open] h2')&&find('.close-dialog[open] button:not(.primary):enabled'),'native launcher exit cancellation')
    if(!nativeCloseRequest?.defaultPrevented)throw Error('native launcher close was not guarded')
    if(find('.close-dialog[open] p'))throw Error('clean launcher unexpectedly showed the discard warning')
    nativeCancel.click()
    await wait(()=>!find('.close-dialog[open]'),'native launcher cancel')
    if(!await allRunning())throw Error('native cancellation stopped a worker')
    await report('launcher native close cancelled')
    // A dirty model editor must still warn before application-wide exit.
    const options=await wait(()=>card(folders[0])?.querySelector('.model-options'),'exit fixture options')
    options.click()
    const edit=await wait(()=>find('[data-editor-open]'),'exit fixture editor')
    edit.click()
    const field=await wait(()=>find('#model-editor-panel input[type=text]:enabled'),'exit fixture name field')
    const draft=field.value+' unsaved'
    field.value=draft
    field.dispatchEvent(new Event('input',{bubbles:true}))
    await wait(()=>find('.editor-actions.dirty'),'dirty draft')
    // Use the native host's exact cancellable notification to exercise the
    // dirty-editor guard. Confirm still sends the real emu-close IPC.
    const requestClose=()=>{
      const event=new Event('emu-before-close',{cancelable:true})
      if(window.dispatchEvent(event)||!event.defaultPrevented)throw Error('launcher exit was not guarded')
    }
    requestClose()
    const cancel=await wait(()=>find('.close-dialog[open] p')&&find('.close-dialog[open] button:not(.primary):enabled'),'dirty launcher exit cancellation')
    cancel.click()
    await wait(()=>!find('.close-dialog[open]'),'launcher cancel')
    if(field.value!==draft||!find('.editor-actions.dirty')||!await allRunning())throw Error('cancel changed draft or stopped a worker')
    await report('launcher dirty close cancelled')
    requestClose()
    const confirm=await wait(()=>find('.close-dialog[open] p')&&find('.close-dialog[open] .primary:enabled'),'dirty launcher exit confirmation')
    if(!await allRunning())throw Error('worker stopped before confirmation')
    await report('launcher exit confirmed')
    confirm.click()
  }
  async function run(){
    await report('loaded '+location.pathname)
    if(launcherExit)return runLauncherExit()
    if(location.pathname==='/'){
      const fixture=()=>[...document.querySelectorAll('article')].find(el=>
        el.querySelector('.folder')?.textContent.trim()==='fixture-browser')
      await wait(fixture,'fixture card')
      await wait(()=>find('.license-link'),'startup metadata')
      const startup=find('.startup-dialog[open]')
      if(startup)startup.querySelector('button[autofocus]').click()
      await wait(()=>!find('dialog[open]'),'startup notice closed')
      find('nav button:last-child').click()
      const fps=await wait(()=>find('.settings [name=lcdFps]:enabled'),'LCD settings')
      if(fps.value!=='30'||find('.settings [name=lcdGhosting]').checked)throw Error('wrong LCD preferences')
      const stopOnClose=[...document.querySelectorAll('.settings [role=switch]')].at(-1)
      if(!stopOnClose || stopOnClose.disabled)throw Error('stop-on-close setting')
      if(!stopOnClose.checked)stopOnClose.click()
      await wait(()=>stopOnClose.checked&&localStorage.getItem('casioemu.stopOnClose')==='true','persisted stop-on-close preference')
      if(!find('.settings [name=openLogs]'))throw Error('native-only log directory action')
      const actions=JSON.parse(await nativeGet('/api/desktop/actions'))
      if(!actions.includes('native-files'))throw Error('native file picker capability')
      await wait(()=>find('.settings [name=exportLogs]:enabled'),'diagnostic export action')
      const diagnostic=await nativeGet('/api/settings/logs/export')
      if(!diagnostic.startsWith('CasioEmuMsvc diagnostics\nVersion: ')||!diagnostic.includes('Desktop started'))
        throw Error('invalid native diagnostic snapshot')
      if(requireBinary){
        find('.settings [name=openLogs]').click()
        await wait(()=>!find('.settings [name=openLogs]').disabled,'log directory request')
      }
      await report('diagnostics')
      find('nav button:nth-child(2)').click()
      const card=await wait(fixture,'return to local models')
      await wait(()=>find('button.package-picker:enabled'),'native package picker')
      await report('launcher')
      card.querySelector('.primary').click()
      const running=()=>find('article .stop')
      await wait(running,'running instance')
      await wait(()=>!running(),'stop on window close')
      await report('stopped')
      window.close()
      const exit=await wait(()=>find('.close-dialog[open] .primary:enabled'),'launcher close confirmation')
      await report('launcher close confirmation')
      exit.click()
    }else if(location.pathname==='/emu/'){
      const lcd=await wait(()=>!find('.connection-message') && find('.machine img')?.naturalWidth && find('.lcd'),'panel and LCD')
      const pixels=()=>lcd.toDataURL()
      const key=type=>window.dispatchEvent(new KeyboardEvent(type,{key:'1',code:'Digit1',bubbles:true,cancelable:true}))
      await delay(500)
      const initial=pixels()
      key('keydown')
      await wait(()=>pixels()!==initial,'key down changed LCD')
      key('keyup')
      await wait(()=>pixels()===initial,'key up restored LCD')
      await checkBinary(3)
      await report('lcd')
      const menu=await wait(()=>find('.device-menu:enabled'),'device menu')
      menu.click()
      const button=await wait(()=>find('.menu button:last-child'),'debugger menu')
      button.click()
      await wait(()=>report('debugger-ready?'),'debugger window')
      await wait(()=>localStorage.getItem('casioemu.stopOnClose')==='true','emulator inherited stop-on-close preference')
      // Cancel closing from the Back button, then exercise the native close
      // guard below. Both routes use the actual Vue confirmation; cancellation
      // must leave the running worker and LCD responsive.
      const back=await wait(()=>find('.device-bar button:first-child:enabled'),'device Back button')
      back.click()
      const cancel=await wait(()=>find('.close-dialog[open] button:not(.primary):enabled'),'stop cancellation dialog')
      cancel.click()
      await wait(()=>!find('.close-dialog[open]'),'cancelled close')
      key('keydown')
      await wait(()=>pixels()!==initial,'key down after cancelled close')
      key('keyup')
      await wait(()=>pixels()===initial,'key up after cancelled close')
      await report('stop cancelled')
      window.close()
      const confirm=await wait(()=>find('.close-dialog[open] .primary:enabled'),'stop confirmation')
      await report('stop confirmation')
      confirm.click()
    }else if(location.pathname==='/debugger/'){
      const tab=await wait(()=>find('#tab-hardware'),'hardware tab')
      await wait(()=>find('#panel-watch'),'initial debugger Watch')
      if(skinRequests)throw Error('standalone debugger requested its unused device skin')
      tab.click()
      // The fixture has no raster status artwork. Hardware LCD capture must
      // render normally, without retrieving the full calculator skin.
      const preview=await wait(()=>find('#panel-hardware canvas')?.getBoundingClientRect().width &&
        find('#panel-hardware .bar button:enabled') && find('#panel-hardware canvas'),'hardware LCD preview')
      await wait(()=>preview.getContext('2d').getImageData(0,0,1,1).data[3]===255,'painted LCD preview')
      if(skinRequests)throw Error('unnecessary skin transfer to standalone debugger')
      await checkBinary(1)
      await report('debugger')
    }
  }
  window.addEventListener('DOMContentLoaded',()=>run().catch(fail))
})()
