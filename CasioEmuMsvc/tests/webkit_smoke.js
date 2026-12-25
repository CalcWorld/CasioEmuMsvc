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
  const find=selector=>document.querySelector(selector)
  async function run(){
    await report('loaded '+location.pathname)
    if(location.pathname==='/'){
      const fixture=()=>[...document.querySelectorAll('article')].find(el=>
        el.querySelector('.folder')?.textContent.trim()==='fixture-browser')
      await wait(fixture,'fixture card')
      for(const dlg of document.querySelectorAll('dialog[open]'))dlg.close()
      find('nav button:last-child').click()
      const fps=await wait(()=>find('.settings [name=lcdFps]:enabled'),'LCD settings')
      if(fps.value!=='30'||find('.settings [name=lcdGhosting]').checked)throw Error('wrong LCD preferences')
      if(!find('.settings [name=openLogs]'))throw Error('native-only log directory action')
      // Exercise the actual settings button and native IPC binary download. The
      // OS save panel is not opened by this headless smoke.
      let diagnostic='',download=''
      const create=URL.createObjectURL,click=HTMLAnchorElement.prototype.click
      URL.createObjectURL=function(blob){void blob.text().then(value=>diagnostic=value);return create.call(this,blob)}
      HTMLAnchorElement.prototype.click=function(){if(this.download==='CasioEmu-diagnostics.txt')download=this.download;else click.call(this)}
      try{
        find('.settings [name=exportLogs]').click()
        await wait(()=>diagnostic&&download,'diagnostic export')
        if(!diagnostic.startsWith('CasioEmuMsvc diagnostics\nVersion: ')||!diagnostic.includes('Desktop started'))
          throw Error('invalid native diagnostic snapshot')
      }finally{URL.createObjectURL=create;HTMLAnchorElement.prototype.click=click}
      if(requireBinary){
        find('.settings [name=openLogs]').click()
        await wait(()=>!find('.settings [name=openLogs]').disabled,'log directory request')
      }
      await report('diagnostics')
      find('nav button:nth-child(2)').click()
      const card=await wait(fixture,'return to local models')
      await report('launcher')
      card.querySelector('.primary').click()
      const running=()=>find('article .stop')
      await wait(running,'running instance')
      await wait(()=>!running(),'stop on window close')
      await report('stopped')
      window.close()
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
      find('.workspace').dispatchEvent(new MouseEvent('contextmenu',{clientX:5,clientY:5,bubbles:true}))
      const button=await wait(()=>find('.menu button:last-child'),'debugger menu')
      button.click()
      await wait(()=>report('debugger-ready?'),'debugger window')
      document.dispatchEvent(new CustomEvent('casio-native-request',{detail:'emu-stop-on-close'}))
      await delay(200)
      window.close()
    }else if(location.pathname==='/debugger/'){
      const tab=await wait(()=>find('#tab-hardware'),'hardware tab')
      tab.click()
      await wait(()=>find('#panel-hardware button'),'hardware panel')
      await checkBinary(1)
      await report('debugger')
    }
  }
  window.addEventListener('DOMContentLoaded',()=>run().catch(fail))
})()
