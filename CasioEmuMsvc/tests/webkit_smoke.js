// Injected into a temporary copy of the production site by webkit_smoke.py.
// A loopback image reports checkpoints. All app operations use real native IPC.
(()=>{
  const endpoint='__REPORT_URL__'
  const requireBinary='__REQUIRE_BINARY__'==='yes'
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
  try{localStorage.setItem('casioemu.checkUpdates','false')}catch{}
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
  async function run(){
    await report('loaded '+location.pathname)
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
