// Injected into a temporary copy of the production site by webkit_smoke.py.
// A loopback image reports checkpoints. All app operations use real native IPC.
(()=>{
  const endpoint='__REPORT_URL__'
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
  let binary=false
  window.addEventListener('message',e=>{
    if(e.source===window && e.data?.type==='casio-native-packet' && e.data.data?.byteLength)binary=true
  })
  const find=selector=>document.querySelector(selector)
  async function run(){
    await report('loaded '+location.pathname)
    if(location.pathname==='/'){
      const card=await wait(()=>[...document.querySelectorAll('article')].find(el=>
        el.querySelector('.folder')?.textContent.trim()==='fixture-browser'),'fixture card')
      for(const dlg of document.querySelectorAll('dialog[open]'))dlg.close()
      await report('launcher')
      card.querySelector('.primary').click()
      const running=()=>find('article .stop')
      await wait(running,'running instance')
      await wait(()=>!running(),'stop on window close')
      await report('stopped')
    }else if(location.pathname==='/emu/'){
      const lcd=await wait(()=>!find('.connection-message') && find('.machine img')?.naturalWidth && find('.lcd'),'panel and LCD')
      const pixels=()=>lcd.toDataURL()
      const key=type=>window.dispatchEvent(new KeyboardEvent(type,{key:'1',code:'Digit1',bubbles:true,cancelable:true}))
      await delay(500)
      const initial=pixels()
      key('keydown')
      await wait(()=>pixels()!==initial,'key down changed LCD')
      const held=pixels()
      key('keyup')
      await wait(()=>pixels()!==held,'key up changed LCD')
      await report(binary?'binary':'base64')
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
      await report('debugger')
    }
  }
  window.addEventListener('DOMContentLoaded',()=>run().catch(fail))
})()
