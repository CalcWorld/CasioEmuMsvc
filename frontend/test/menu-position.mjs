// Run against a production Vite build: node frontend/test/menu-position.mjs <dist>
// Synthetic catalog, panel and MessagePack packets; actual Vue menus and browser hit-testing.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
import {resolve,extname} from 'node:path'
import {encode} from '@msgpack/msgpack'
const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT||'playwright')
const dist=resolve(process.argv[2]||'frontend/dist')
const face=[0,0,140,300],pixel=[10,20,1,1]
const models=Array.from({length:28},(_,i)=>({id:String(1000+i),folder:'synthetic-'+(i+1),name:'fx-'+(i+1)+' Fixture',
  hardware:4,real:false,state:'off',instanceId:null,activePresentation:null,width:140,height:300,
  source:face,face,board:true,panelRevision:'synthetic'}))
const responses={
  '/api/local/models':{models,selected:'',modelTransfer:true,onlineModels:false},
  '/api/instances':{instances:[{...models[0],modelId:models[0].id,online:false,state:'running'}]},
  '/api/startup':{notice:'Synthetic notice',licenses:'Synthetic licenses',tag:'fixture',commit:'fixture'},
  '/api/desktop/actions':['native-files','shortcut','reveal']
}
const panel='<svg xmlns="http://www.w3.org/2000/svg" width="140" height="300"><rect width="140" height="300" fill="#ddd"/></svg>'
const packets=[['model',1,'Fixture',face,face,[],1,1,pixel,pixel,[],true,'',[0,0,0]],
  ['frame',1,false,new Uint8Array(1),new Uint8Array(),[],0]].map(packet=>Buffer.from(encode(packet)))
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try{
  for(const native of [false,true]){
    const origin=native?'https://casioemu.invalid':'http://127.0.0.1:8796'
    const context=await browser.newContext({locale:'zh-CN',viewport:{width:1120,height:780}})
    await context.addInitScript(({native,responses,packets})=>{
      localStorage.setItem('casioemu.locale','zh_CN')
      localStorage.setItem('casioemu.checkUpdates','false')
      const d=new Date()
      localStorage.setItem('casioemu.startup.license.day',[d.getFullYear(),d.getMonth()+1,d.getDate()].map(n=>String(n).padStart(2,'0')).join('-'))
      if(!native)return
      if(!window.chrome)Object.defineProperty(window,'chrome',{value:{},configurable:true})
      const events=[],bodies=new Map(),streams=new Map(),enc=new TextEncoder()
      const emit=data=>setTimeout(()=>events.forEach(fn=>fn({data})),0)
      const next=id=>{const s=streams.get(id);if(s?.length)emit({type:'packet',id,payload:s.shift()})}
      Object.defineProperty(window.chrome,'webview',{configurable:true,value:{
        addEventListener(type,fn){if(type==='message')events.push(fn)},
        postMessage(raw){
          if(typeof raw!=='string'||!raw.startsWith('{'))return
          const m=JSON.parse(raw)
          if(m.type==='request'){
            const val=responses[m.path],status=val!==undefined?200:m.path==='/api/startup/update'?204:404
            const bytes=val===undefined?new Uint8Array():enc.encode(JSON.stringify(val))
            if(bytes.length)bodies.set(m.id,{bytes,offset:0})
            emit({type:'reply',id:m.id,status,length:bytes.length,headers:{'Content-Type':'application/json'}})
          }else if(m.type==='pull'){
            const b=bodies.get(m.id),bytes=b.bytes.slice(b.offset,b.offset+48*1024)
            b.offset+=bytes.length;if(b.offset===b.bytes.length)bodies.delete(m.id)
            emit({type:'chunk',id:m.id,payload:btoa(String.fromCharCode(...bytes))})
          }else if(m.type==='open'){
            streams.set(m.id,[...packets]);emit({type:'opened',id:m.id});next(m.id)
          }else if(m.type==='credit')next(m.id)
          else if(m.type==='close')streams.delete(m.id)
          else if(m.type==='cancel')bodies.delete(m.id)
        }
      }})
    },{native,responses,packets:packets.map(p=>p.toString('base64'))})
    await context.route('**/*',async route=>{
      const u=new URL(route.request().url());assert.equal(u.origin,origin)
      if(u.pathname in responses)return route.fulfill({json:responses[u.pathname]})
      if(u.pathname==='/api/startup/update')return route.fulfill({status:204})
      if(u.pathname.endsWith('/panel'))return route.fulfill({contentType:'image/svg+xml',body:panel})
      const file=resolve(dist,'.'+(['/','/emu/'].includes(u.pathname)?'/index.html':u.pathname))
      assert.ok(file.startsWith(dist+'/')||file.startsWith(dist+'\\'))
      const contentType={'.html':'text/html','.js':'text/javascript','.css':'text/css','.ico':'image/x-icon'}[extname(file)]||'application/octet-stream'
      try{return route.fulfill({contentType,body:await readFile(file)})}
      catch{return route.fulfill({status:404,body:''})}
    })
    const page=await context.newPage(), errors=[]
    page.setDefaultTimeout(6000);page.on('pageerror',e=>errors.push(e.message))
    if(!native)await page.routeWebSocket('**/ws?id=1000',ws=>packets.forEach(p=>ws.send(p)))
    await page.goto(origin+'/')
    await page.locator('.cards article').last().waitFor()
    await page.locator('.license-link').waitFor()
    for(const row of [0,23]){
      const card=page.locator('.cards article').nth(row),button=card.getByRole('button',{name:'选项',exact:true})
      // The scrolled card is aligned to the viewport bottom to exercise upward placement.
      if(row)await button.evaluate(b=>b.scrollIntoView({block:'end'}))
      await button.click()
      const menu=card.locator('.model-menu')
      await menu.waitFor({state:'attached'})
      await page.waitForFunction(()=>{const m=document.querySelector('.model-menu');return Boolean(m?.style.left&&m?.style.top)})
      const state=await menu.evaluate(m=>{
        const r=m.getBoundingClientRect(),a=m.closest('article'),t=a.querySelector('.model-options').getBoundingClientRect()
        const b=m.querySelector('button:nth-child(2)').getBoundingClientRect()
        return {position:getComputedStyle(m).position,clipping:getComputedStyle(a).overflow,offsetParent:m.offsetParent?.tagName??null,
          scrollY:window.scrollY,menu:[r.left,r.top,r.right,r.bottom],trigger:[t.left,t.top,t.right,t.bottom],viewport:[innerWidth,innerHeight],
          hit:!!document.elementFromPoint(b.x+b.width/2,b.y+b.height/2)?.closest('.model-menu')}
      })
      assert.equal(state.position,'fixed',JSON.stringify(state))
      assert.equal(state.offsetParent,null);assert.equal(state.clipping,'hidden');assert.equal(state.hit,true,JSON.stringify(state))
      assert.ok(state.menu[0]>=0&&state.menu[1]>=0&&state.menu[2]<=state.viewport[0]&&state.menu[3]<=state.viewport[1])
      if(row){assert.ok(state.scrollY>0);assert.ok(state.menu[3]<state.trigger[1],JSON.stringify(state))}
      else assert.ok(state.menu[1]>state.trigger[3],JSON.stringify(state))
      await menu.getByRole('button',{name:'导出',exact:true}).click()
      const dialog=page.locator('.export-dialog[open]')
      await dialog.waitFor()
      assert.equal((await dialog.locator('.package-name').textContent()).trim(),'synthetic-'+(row+1)+'.package')
      await dialog.locator('button[type=button]').click();await dialog.waitFor({state:'hidden'})
      console.log('PASS',native?'WebView2-shaped':'HTTP',row?'scrolled options above trigger':'first options below trigger',JSON.stringify(state.menu))
    }
    await page.goto(origin+'/emu/#?id=1000')
    await page.locator('.device-menu:enabled').waitFor()
    await page.locator('.device-menu').click()
    const menu=page.locator('.device-shell > .menu');await menu.waitFor()
    const device=await menu.evaluate(m=>{
      const shell=m.parentElement.getBoundingClientRect(),r=m.getBoundingClientRect()
      return {position:getComputedStyle(m).position,anchored:m.offsetParent===m.parentElement,
        top:r.top-shell.top,right:shell.right-r.right,width:r.width,height:r.height,shellHeight:shell.height}
    })
    assert.equal(device.position,'absolute');assert.equal(device.anchored,true)
    assert.ok(Math.abs(device.top-46)<1&&Math.abs(device.right-5)<1,JSON.stringify(device))
    assert.ok(device.width<=260&&device.height<=device.shellHeight-50)
    await menu.locator('a + button').click()
    const zoom=page.locator('.zoom-controls')
    await zoom.waitFor();await menu.waitFor({state:'detached'})
    assert.equal(await zoom.locator('button').count(),1)
    for(const width of [1120,350]){
      await page.setViewportSize({width,height:780})
      const bar=await page.locator('.device-bar').boundingBox()
      assert.equal((await zoom.boundingBox()).y,bar.y+bar.height+8)
      await zoom.locator('button').hover()
      assert.ok(await zoom.evaluate(node=>{
        const r=node.getBoundingClientRect()
        return !node.contains(document.elementFromPoint(r.right-1,r.top+1))
      }))
    }
    await zoom.locator('button').click()
    await zoom.waitFor({state:'detached'})
    // The Android smoke test can open the menu and select an action within
    // one clock tick. The action must also dismiss the newly mounted menu.
    const rapid=await page.evaluate(async()=>{
      const now=Date.now, tick=now()
      Date.now=()=>tick
      try{
        document.querySelector('.device-menu').click()
        await Promise.resolve()
        document.querySelector('.device-shell > .menu button[aria-expanded]').click()
        await Promise.resolve()
        return {panel:!!document.querySelector('aside.debug'),menu:!!document.querySelector('.device-shell > .menu')}
      }finally{Date.now=now}
    })
    assert.deepEqual(rapid,{panel:true,menu:false})
    console.log('PASS',native?'WebView2-shaped':'HTTP','device menu and Zoom action',JSON.stringify(device))
    assert.deepEqual(errors,[]);await context.close()
  }
}finally{await browser.close()}
