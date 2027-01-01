// Exercise actual production Vue in Chromium, with synthetic HTTP/WebSocket
// and Android-shaped WebMessage/ArrayBuffer endpoints. No ROM or native device
// is required. node frontend/test/debugger-live.mjs <dist>
// RAM_UI_ONLY=1 exercises physical Chromium touch and mocked visual viewport;
// FLOAT_UI_ONLY=1 exercises embedded debugger windows and complete hex edits.
// WINDOW_UI_ONLY=1 exercises independent opacity and wide memory scrolling.
// WASM_DEBUGGER_DIST=<vite --mode debugger output> also exercises the actual
// WASM debugger entry against a synthetic exchange peer (no Wasm execution).
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
import {resolve,extname,sep} from 'node:path'
import {encode,decode} from '@msgpack/msgpack'
const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT||'playwright')
const dist=resolve(process.argv[2]||'frontend/dist')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM,args:process.env.WINDOW_UI_ONLY?['--disable-features=OverlayScrollbar']:[],
  ignoreDefaultArgs:process.env.WINDOW_UI_ONLY?['--hide-scrollbars']:[]})
const failures=[],wait=ms=>new Promise(ok=>setTimeout(ok,ms))
const windowUi=process.env.WINDOW_UI_ONLY==='1'
const floatUi=process.env.FLOAT_UI_ONLY==='1'||windowUi
const ramBase=0x9000,ramSize=0x8000,total=2048
const longLabel='custom_function_name_longer_than_the_old_fixed_instruction_column_測試'
const custom='fixture_entry',local='.l_4'
const symbols=[['Ram',ramBase,16,'Named memory'],['Code',64,1,custom],['Code',84,1,longLabel]]
for(let i=0;i<2000;i++)symbols.push(['Code',512+i*2,1,'test_label_'+i])
const caps={spaces:[['Ram',ramBase,ramSize,8,true]],labels:true,liveMemory:true,unit:'byte',architecture:'nX-U16',codeMap:[],limits:{clockExponent:[1,28],clockHz:[1,268435456]}}
if(process.env.RAM_UI_ONLY){caps.spaces.push(['Rom',0,ramSize,8,false]);caps.codeMap.push(['Rom',0,0,ramSize,1])}
// T4x explicitly exposes 4-bit WRAM cells; the fixture exercises that same capability.
if(floatUi)caps.spaces.push(['WRAM',0x100,64,4,true],['All',0,0x12000,8,true])
const model={id:'1000',modelId:'1000',name:'Synthetic debugger',folder:'synthetic',hardware:5,real:false,
  state:'running',online:false,instanceId:'1000',activePresentation:null,width:284,height:597,
  source:[0,0,284,597],face:[0,0,284,597],board:true,panelSvg:true,panelRevision:'fixture'}
const asset='<svg xmlns="http://www.w3.org/2000/svg" width="284" height="597"><rect width="284" height="597" fill="#608090"/></svg>'
const responses={'/api/local/models':{models:[model],selected:'',modelTransfer:true,onlineModels:false},
  '/api/instances':{instances:[model]},'/api/settings/lcd':{fps:60,ghosting:false},'/api/desktop/actions':[],
  '/api/plugins':[]}
const modelPacket=['model',1,model.name,model.source,model.face,[[17,'1',[20,510,40,40],'']],1,1,[8,8,1,1],[8,8,1,1],[],true,'',[0,0,0],{subscriptions:true,panelSvg:true}]
const pc=64
const names=new Map([[32,custom],[34,local],[42,longLabel],[100,'f_c8'],[total-2,'.l_last'],[total-1,'last_label']])
for(let i=36;i<42;i++)names.set(i,'dense_'+i)
const allRows=Array.from({length:total},(_,i)=>[i*2,'1234',i===32?'BL      $00054':'NOP',i===32?84:-1,names.get(i)||'',i===32?longLabel:''])
function codePage(start,byAddress,count,breaks){
  const index=byAddress?Math.max(0,Math.floor(start/2)-6):Math.max(0,Math.min(total-1,start))
  const rows=allRows.slice(index,index+count)
  return {index,total,rows,display:rows.map(r=>r[3]>=0?'BL      '+r[5]:r[2]),breaks,pc,reason:''}
}
try {
  for(const mode of (windowUi?(process.env.WINDOW_UI_MODES?.split(',')??['http','touch','native','standalone',...(process.env.WASM_DEBUGGER_DIST?['wasm']:[])]):process.env.RAM_UI_ONLY?(process.env.RAM_UI_MODES?.split(',')??['touch','native',...(process.env.WASM_DEBUGGER_DIST?['wasm']:[])]):['http','native'])){
    const native=mode==='native',wasm=mode==='wasm',touch=!['http','standalone'].includes(mode)
    const modeDist=wasm?resolve(process.env.WASM_DEBUGGER_DIST):dist
    const label=wasm?'WASM debugger entry/fixture exchange':native?'Android-shaped IPC':touch?'HTTP/WS touch':mode==='standalone'?'HTTP standalone debugger':'HTTP/WS',origin=native?'https://appassets.androidplatform.net':'http://127.0.0.1:8796'
    const context=await browser.newContext({locale:'en-US',hasTouch:touch,viewport:touch?{width:420,height:900}:{width:1300,height:900}})
    context.setDefaultTimeout(10000)
    const ram=new Uint8Array(ramSize),wram=new Uint8Array(64),all=new Uint8Array(0x12000);ram[4]=0x11
    const bank=space=>space==='Ram'?[ram,ramBase]:space==='WRAM'?[wram,0x100]:space==='All'?[all,0]:undefined
    let sp=ramBase+2,cursor=ramBase+3,paused=false,seq=0,revision=0,ws,page,breaks=[]
    const streams=new Map(),commands=[],errors=[],wasmQueue=[]
    let holdTool,releaseHeld
    const push=async packet=>{
      const bytes=Buffer.from(encode(packet))
      if(native)await page.evaluate(b64=>window.fixturePush(b64),bytes.toString('base64'))
      else if(wasm)wasmQueue.push(packet)
      else ws.send(bytes)
    }
    const frame=()=>push(['frame',++seq,paused,Uint8Array.of(seq%2?255:0),new Uint8Array(),[],0,revision])
    const registers=()=>[['PC',pc,0xffffff],['SP',sp,65535]]
    const watch=()=>({pc,sp,stack:[],reason:paused?'breakpoint':'',trace:false,capacity:256,mode:'RUN'})
    function streamData([,id,generation,,name,space,start,count]){
      const region=bank(space)
      const data=name==='memory'?{data:region?region[0].slice(start-region[1],start-region[1]+count):new Uint8Array(count),sp,cursor}:
        name==='position'?{pc}:name==='watch'?watch():name==='cpu'?{architecture:'nX-U16',paused,registers:registers()}:{}
      return push(['update',id,generation,revision,'',data])
    }
    async function memory(){for(const stream of streams.values())if(stream[4]==='memory')await streamData(stream)}
    async function receive(data){
      const message=decode(data),[op,id,kind,tool,...args]=message
      commands.push(message)
      if(op==='subscribe'){streams.set(id,message);await streamData(message);return}
      if(op==='unsubscribe'){streams.delete(id);return}
      if(floatUi&&op==='pause'){paused=id;revision++;await frame();return}
      if(op!=='debug')return
      let result
      if(kind==='tool'){
        if(tool==='caps')result=caps
        else if(tool==='releaseCode')result=true
        else if(tool==='plugins')result=[]
        else if(tool==='labels')result=symbols
        else if(tool==='watch')result=watch()
        else if(tool==='code')result=codePage(...args.slice(0,3),breaks)
        else if(tool==='poke'||tool==='writeBlock'){
          const [bytes,base]=bank(args[0]),at=args[1]-base,values=tool==='poke'?[args[2]]:args[2]
          assert.ok(at>=0&&at+values.length<=bytes.length)
          bytes.set(values,at);revision++;result=tool==='poke'?true:values.length
        }
        else if(tool==='exec'){breaks=args[1]?breaks.filter(b=>b[0]!==args[0]):[[args[0],true,0,0]];revision++;result=true}
        else if(tool==='find')result=84
        else if(floatUi&&tool==='run')result=true
        else if(tool==='export')result={text:'fixture-only\n',total:8192}
        else if(tool==='points')result={memory:[],exec:breaks,compare:0,target:0}
        else throw Error('unexpected fixture tool '+tool)
      }
      if(holdTool && tool===holdTool){
        holdTool=undefined
        await new Promise(resolve=>releaseHeld=resolve)
        releaseHeld=undefined
      }
      await push(['debug',id,'',paused,'nX-U16',registers(),result??null])
      if(tool==='poke'||tool==='writeBlock'){await memory();await frame()}
      if(tool==='exec')await frame()
    }
    async function check(name,fn){
      try{await fn();console.log('PASS',label,name)}
      catch(e){failures.push(label+' '+name+': '+e.message);console.log('FAIL',label,name,e.stack)}
    }
    try{
      await context.exposeBinding('fixtureReceive',(_,payload)=>receive(Buffer.from(payload,'base64')))
      if(wasm)await context.exposeBinding('fixtureExchange',async(_,payload)=>{
        const bytes=Buffer.from(payload,'base64'),message=decode(bytes)
        if(message[0]==='attach'){
          streams.clear();wasmQueue.length=0
          wasmQueue.push(modelPacket,['frame',0,false,Uint8Array.of(0),new Uint8Array(),[],0,0])
        }else if(message[0]!=='poll'&&message[0]!=='detach')await receive(bytes)
        return Buffer.from(encode(wasmQueue.splice(0))).toString('base64')
      })
      await context.addInitScript(({origin,native,responses,hello,first})=>{
        if(location.origin!==origin)return
        localStorage.setItem('casioemu.checkUpdates','false')
        localStorage.setItem('casioemu.stopOnClose','false')
        if(!native)return
        const bodies=new Map(),channels=new Map(),encoder=new TextEncoder()
        const bytes=s=>Uint8Array.from(atob(s),c=>c.charCodeAt(0))
        const emit=data=>setTimeout(()=>window.casioAndroid.onmessage?.({data}),0)
        const next=id=>{
          const ch=channels.get(id)
          if(!ch||ch.inFlight||!ch.queue.length)return
          ch.inFlight=true
          emit({type:'packet',id,binary:true,length:bytes(ch.queue[0]).length})
        }
        window.fixturePush=data=>{const id=[...channels.keys()][0],ch=channels.get(id);if(ch){ch.queue.push(data);next(id)}}
        window.casioAndroid={onmessage:null,postMessage(raw){
          if(raw.startsWith('android-packet:')){
            const [,ch,nonce]=raw.split(':'),id=Number(ch),packet=bytes(channels.get(id).queue[0])
            const buf=new ArrayBuffer(packet.length+8),view=new DataView(buf)
            view.setUint32(0,id,true);view.setUint32(4,Number(nonce),true)
            new Uint8Array(buf,8).set(packet);emit(buf);return
          }
          if(!raw.startsWith('{'))return
          const {type,id,path,payload}=JSON.parse(raw)
          if(type==='request'){
            const val=responses[path],data=val===undefined?new Uint8Array():encoder.encode(JSON.stringify(val))
            if(data.length)bodies.set(id,{data,at:0})
            emit({type:'reply',id,status:val!==undefined?200:path.startsWith('/api/startup')?204:404,length:data.length,headers:{'Content-Type':'application/json'}})
          }else if(type==='pull'){
            const entry=bodies.get(id),part=entry.data.slice(entry.at,entry.at+48*1024)
            entry.at+=part.length;if(entry.at===entry.data.length)bodies.delete(id)
            emit({type:'chunk',id,payload:btoa(String.fromCharCode(...part))})
          }else if(type==='open'){channels.set(id,{queue:[hello,first],inFlight:false});emit({type:'opened',id});next(id)}
          else if(type==='credit'){const ch=channels.get(id);if(ch){ch.queue.shift();ch.inFlight=false;next(id)}}
          else if(type==='send')void window.fixtureReceive(payload)
          else if(type==='close')channels.delete(id)
          else if(type==='cancel')bodies.delete(id)
        }}
      },{origin,native,responses,hello:Buffer.from(encode(modelPacket)).toString('base64'),
        first:Buffer.from(encode(['frame',0,false,Uint8Array.of(0),new Uint8Array(),[],0,0])).toString('base64')})
      await context.route('**/*',async route=>{
        const {origin:host,pathname}=new URL(route.request().url())
        if(host!==origin)return route.abort()
        if(wasm&&pathname==='/fixture-host')return route.fulfill({contentType:'text/html',body:'<html>WASM synthetic exchange peer</html>'})
        if(pathname in responses)return route.fulfill({json:responses[pathname]})
        if(pathname.startsWith('/api/startup'))return route.fulfill({status:204})
        if(pathname.endsWith('/panel'))return route.fulfill({contentType:'image/svg+xml',body:asset})
        // The standalone debugger resolves ./assets relative to its popup URL.
        const path=wasm&&pathname.startsWith('/debugger/assets/')?pathname.slice('/debugger'.length):pathname
        const file=resolve(modeDist,'.'+(['/','/emu/','/debugger/'].includes(path)?'/index.html':path))
        assert.ok(file.startsWith(modeDist+sep))
        const contentType={'.html':'text/html','.js':'text/javascript','.css':'text/css','.ico':'image/x-icon'}[extname(file)]||'application/octet-stream'
        try{return route.fulfill({contentType,body:await readFile(file)})}catch{return route.fulfill({status:404})}
      })
      if(!native&&!wasm)await context.routeWebSocket('**/ws?id=1000',socket=>{
        ws=socket;socket.onMessage(data=>receive(data).catch(e=>errors.push(String(e))))
        socket.send(Buffer.from(encode(modelPacket)));socket.send(Buffer.from(encode(['frame',0,false,Uint8Array.of(0),new Uint8Array(),[],0,0])))
      })
      if(windowUi)await context.addInitScript(()=>{
        if(localStorage.getItem('casioemu.debug.opacity.active')===null)localStorage.setItem('casioemu.debug.opacity.active','75')
        if(localStorage.getItem('casioemu.debug.opacity.idle')===null)localStorage.setItem('casioemu.debug.opacity.idle','35')
        localStorage.setItem('casioemu.debug.layout',JSON.stringify({left:820,top:130,width:420,height:620}))
      })
      if(process.env.RAM_UI_ONLY)await context.addInitScript(()=>localStorage.setItem('casioemu.debug.layout',JSON.stringify({left:8,top:570,width:400,height:320})))
      page=await context.newPage()
      if(wasm){
        const peer=page
        await peer.goto(origin+'/fixture-host')
        await peer.evaluate(()=>{
          window.casioEmuCoreTools={exchange:async(_,packet)=>{
            const reply=await window.fixtureExchange(btoa(String.fromCharCode(...packet)))
            return Uint8Array.from(atob(reply),c=>c.charCodeAt(0))
          }}
        })
        ;[page]=await Promise.all([peer.waitForEvent('popup'),peer.evaluate(()=>{window.open('/debugger/#?id=1000','_blank','popup,width=420,height=900')})])
      }else await page.goto(origin+(floatUi?(mode==='standalone'?'/debugger/#?id=1000':'/emu/#?id=1000&debug=docked'):((native||touch&&process.env.RAM_UI_ONLY)?'/emu/':'/debugger/')+'#?id=1000'))
      page.on('pageerror',e=>errors.push(e.message))
      if(!floatUi&&!wasm&&(native||touch&&process.env.RAM_UI_ONLY)){
        await page.locator('.device-menu').click()
        await page.locator('.device-shell .menu button[aria-expanded]').click()
      }
      if(floatUi){
        const el=q=>page.locator(q),pick=el('.dock-picker select').first()
        const click=async(locator,options)=>touch?locator.tap(options):locator.click(options)
        const floating=id=>el('.float-slot:has(#panel-'+id+')')
        const tab=async id=>{
          const choice=el('.tab-picker:not(.dock-picker) select').filter({has:el('option[value="'+id+'"]')}).first()
          await choice.selectOption(id);await el('#panel-'+id).waitFor({state:'visible'})
        }
        const detach=async id=>{
          await tab(id)
          await el('.tab-strip').filter({has:el('#tab-'+id)}).locator('.dock-picker select').selectOption('float')
          await floating(id).waitFor()
        }
        const maximize=async()=>{if(!await el('.debug.maximized').count())await click(el('.maximize'))}
        const reset=async()=>{await pick.selectOption('reset');await el('.dock-picker select').first().waitFor()}
        const drag=async(locator,x2,y2)=>{
          const box=await locator.boundingBox(),x=box.x+Math.min(20,box.width/2),y=box.y+box.height/2
          if(touch){
            const cdp=await context.newCDPSession(page)
            try{
              await cdp.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x,y,id:1}]})
              for(let i=1;i<=8;i++)await cdp.send('Input.dispatchTouchEvent',{type:'touchMove',touchPoints:[{x:x+(x2-x)*i/8,y:y+(y2-y)*i/8,id:1}]})
              await cdp.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]})
            }finally{await cdp.detach()}
          }else{await page.mouse.move(x,y);await page.mouse.down();await page.mouse.move(x2,y2,{steps:8});await page.mouse.up()}
        }
        await el('.dock-picker select').first().waitFor()
        if(windowUi){
          const main=el('aside.debug'),standalone=await main.evaluate(n=>n.classList.contains('standalone'))
          const opacity=locator=>locator.evaluate(n=>Number(getComputedStyle(n).opacity))
          const floats=()=>el('.float-slot')
          const makeMainFloat=async()=>{
            if(!standalone&&!await main.evaluate(n=>n.classList.contains('floating')))await click(el('.toggle-dock'))
          }
          function eqOpacity(actual,wanted,message){assert.equal(Math.round(actual*100),Math.round(wanted*100),message)}
          const state=async(ram,code,mainValue,ramValue,codeValue)=>{
            eqOpacity(await opacity(main),mainValue,'main opacity')
            eqOpacity(await opacity(ram),ramValue,'RAM float opacity')
            eqOpacity(await opacity(code),codeValue,'Code float opacity')
            assert.equal(await ram.evaluate(n=>n.classList.contains('float-active')),ramValue===.75)
            assert.equal(await code.evaluate(n=>n.classList.contains('float-active')),codeValue===.75)
          }
          await check('independent window opacity, blur/restore, layering, folding and docked main',async()=>{
            await page.setViewportSize({width:1280,height:900})
            await reset()
            if(!standalone){
              // Docked and maximized containers are still opaque.
              eqOpacity(await opacity(main),1)
              await click(el('.maximize'));eqOpacity(await opacity(main),1)
              await click(el('.maximize'))
              await makeMainFloat()
              eqOpacity(await opacity(main),.75)
            }else{
              await tab('instance')
              assert.equal(await el('#panel-instance .panel-opacity').count(),0)
            }
            await detach('Ram')
            const ram=floating('Ram')
            await detach('code')
            const code=floating('code')
            const title=code.locator('.float-bar strong'),b=await title.boundingBox()
            await drag(title,b.x+Math.min(20,b.width/2)+360,b.y+b.height/2)
            await state(ram,code,standalone?1:.35,.35,.75)
            const z=locator=>locator.evaluate(n=>Number(n.style.zIndex))
            await click(ram.locator('.float-bar strong'))
            await state(ram,code,standalone?1:.35,.75,.35)
            assert.ok(await z(ram)>await z(code))
            // A title is not an input; losing OS/document focus must not
            // forget which actual floating window was selected by the pointer.
            await page.evaluate(()=>window.dispatchEvent(new Event('blur')))
            await state(ram,code,standalone?1:.35,.35,.35)
            await page.evaluate(()=>window.dispatchEvent(new Event('focus')))
            await state(ram,code,standalone?1:.35,.75,.35)
            await click(code.locator('.float-bar [aria-expanded]'))
            await el('#panel-code').waitFor({state:'hidden'})
            await state(ram,code,standalone?1:.35,.35,.75)
            await click(code.locator('.float-bar [aria-expanded]'))
            await el('#panel-code').waitFor()
            await state(ram,code,standalone?1:.35,.35,.75)
            // Keyboard focus inside another window is independent of pointer focus.
            const address=el('#panel-Ram form input').first()
            await address.focus()
            await state(ram,code,standalone?1:.35,.75,.35)
            if(!standalone){
              await click(el('.device-bar strong'))
              await state(ram,code,.35,.35,.35)
              await click(main.locator('.debug-bar strong'))
              await state(ram,code,.75,.35,.35)
              await click(el('.toggle-dock'))
              await state(ram,code,1,.35,.35)
            }
            // The same two preferences also control floating tools in a
            // standalone debugger, never its opaque main container.
            await tab('instance')
            const settings=el('#panel-instance .panel-opacity input')
            assert.equal(await settings.count(),2)
            await settings.nth(0).fill('85')
            await settings.nth(1).fill('25')
            await click(ram.locator('.float-bar strong'))
            eqOpacity(await opacity(ram),.85);eqOpacity(await opacity(code),.25)
            eqOpacity(await opacity(main),1)
            // The active floating window and its z-order survive actual restore.
            await click(ram.locator('.float-bar strong'))
            await page.reload();await ram.waitFor();await code.waitFor()
            eqOpacity(await opacity(ram),.85);eqOpacity(await opacity(code),.25)
            assert.ok(await z(ram)>await z(code))
            await reset()
            assert.equal(await floats().count(),0)
          })
          await reset()
          await check('wide hex grid has a native horizontal scrollbar, sticky addresses and correct virtual height',async()=>{
            await page.setViewportSize({width:420,height:900})
            if(!standalone){
              if(await main.evaluate(n=>n.classList.contains('floating')))await click(el('.toggle-dock'))
              if(!await main.evaluate(n=>n.classList.contains('maximized')))await click(el('.maximize'))
            }
            await reset();await tab('Ram')
            const panel=el('#panel-Ram'),port=panel.locator('.hex-view .virtual-window')
            const options=panel.getByRole('button',{name:'Options',exact:true})
            const chooseCols=async n=>{
              await click(options)
              await panel.locator('.bar select').first().selectOption(String(n))
              const ascii=panel.locator('.bar label').filter({hasText:'ASCII'}).locator('input')
              await ascii.check()
              await click(options)
            }
            await chooseCols(32)
            const metrics=()=>port.evaluate(n=>({
              scrollWidth:n.scrollWidth,width:n.clientWidth,height:n.clientHeight,bar:n.offsetHeight-n.clientHeight,
              left:n.scrollLeft,style:getComputedStyle(n).scrollbarWidth,
              rail:n.parentElement.querySelector('.virtual-rail').getBoundingClientRect().height,
              rows:n.querySelectorAll('.mem-row').length,scale:n.getBoundingClientRect().width/n.offsetWidth,
              sticky:n.querySelector('.mem-row b').getBoundingClientRect().left-n.getBoundingClientRect().left
            }))
            await page.waitForFunction(()=>document.querySelector('#panel-Ram .virtual-window .mem-row'))
            const before=await metrics()
            console.log('wide memory metrics',label,JSON.stringify(before))
            assert.ok(before.scrollWidth>before.width+50)
            assert.notEqual(before.style,'none','a real horizontal scrollbar must not be CSS-hidden')
            const rect=await port.boundingBox()
            if(!touch){
              assert.ok(before.bar>0,'native non-overlay scrollbar reserves measurable space')
              // Drag the actual platform scrollbar thumb, not a fabricated
              // horizontal range slider and not a scripted scrollLeft change.
              const x=rect.x+Math.min(35,before.width*before.width/before.scrollWidth/3)*before.scale
              const y=rect.y+(before.height+before.bar/2)*before.scale
              await page.mouse.move(x,y);await page.mouse.down()
              await page.mouse.move(x+Math.min(125,rect.width/3),y,{steps:8});await page.mouse.up()
            }else{
              // Mobile overlay scrollbars can be transient. The actual touch
              // gesture must still move the horizontally overflowing memory.
              const cdp=await context.newCDPSession(page)
              const x=rect.x+rect.width*.85,y=rect.y+12
              try{
                await cdp.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x,y,id:2}]})
                for(let i=1;i<=8;i++)await cdp.send('Input.dispatchTouchEvent',{type:'touchMove',touchPoints:[{x:x-25*i,y,id:2}]})
                await cdp.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]})
              }finally{await cdp.detach()}
            }
            await page.waitForFunction(()=>document.querySelector('#panel-Ram .virtual-window').scrollLeft>40)
            const moved=await metrics()
            console.log('scrolled memory metrics',label,JSON.stringify(moved))
            assert.ok(Math.abs(moved.sticky)<2,'address column remains frozen')
            assert.ok(Math.abs(moved.rail-moved.height*moved.scale)<2,'virtual rail stops above horizontal scrollbar')
            assert.equal(moved.rows,Math.max(1,Math.floor(moved.height/24)),'do not expose a clipped virtual row')
            const first=()=>panel.locator('.mem-row [data-cell-addr]').first().getAttribute('data-cell-addr').then(Number)
            const initial=await first()
            await port.hover();await page.mouse.wheel(0,72*moved.scale)
            await page.waitForFunction(a=>Number(document.querySelector('#panel-Ram .mem-row [data-cell-addr]').dataset.cellAddr)>a,initial)
            assert.equal(await first(),initial+96)
            // Navigate by keyboard across the offscreen columns and row wrap.
            // One real focused text editor must be retained and revealed.
            const root=await first()
            await click(panel.locator('[data-addr="'+root+'"]'))
            const input=panel.locator('input.hex-cell:focus'),node=await input.elementHandle()
            for(let i=1;i<=32;i++){
              await page.keyboard.press('ArrowRight')
              await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),root+i)
              const visible=await node.evaluate(n=>{
                const port=n.parentElement,r=n.getBoundingClientRect(),p=port.getBoundingClientRect(),a=port.querySelector('.mem-row b').getBoundingClientRect()
                return n===document.activeElement&&r.left>=a.right-2&&r.right<=p.right+2
              })
              assert.ok(visible,'focused cell is revealed past sticky address '+i)
            }
            assert.equal(await node.evaluate(n=>n===document.activeElement),true)
            await page.keyboard.type('BA')
            await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),root+33)
            assert.equal(await node.evaluate(n=>n===document.activeElement),true)
            await page.keyboard.press('Escape');await node.dispose()
            await chooseCols(4)
            await page.waitForFunction(()=>{const n=document.querySelector('#panel-Ram .virtual-window');return n.scrollWidth<=n.clientWidth+1})
            const narrow=await metrics()
            assert.equal(narrow.bar,0)
            assert.ok(Math.abs(narrow.rail-narrow.height*narrow.scale)<2)
          })
          assert.deepEqual(errors,[])
          continue
        }
        await check('mapped calculator key is confined to device, Code shortcuts work in dock and float',async()=>{
          await el('.device-bar button').first().focus()
          let at=commands.length
          await page.keyboard.press('1');await wait(100)
          assert.deepEqual(commands.slice(at).filter(c=>c[0]==='key'),[['key',17,true],['key',17,false]])
          await tab('code')
          const pcBtn=el('#panel-code button[title="Ctrl+G"]')
          const verify=async()=>{
            await pcBtn.focus();at=commands.length
            await page.keyboard.press('1');await wait(80)
            assert.deepEqual(commands.slice(at).filter(c=>c[0]==='key'),[])
            await page.keyboard.press('Control+f')
            await el('#panel-code form.bar').waitFor({state:'visible'})
            await page.keyboard.press('Escape');await el('#panel-code form.bar').waitFor({state:'hidden'})
          }
          await verify()
          await detach('code')
          try{await verify()}finally{await click(floating('code').locator('.close-panel'))}
        })
        for(const detached of [false,true])await check((detached?'floating':'docked')+' Code input retains focus and debugger shortcuts',async()=>{
          await tab('code')
          if(detached)await detach('code')
          try{
            const panel=el('#panel-code'),search=panel.locator('form.bar'),query=search.locator('input')
            const address=panel.locator('form:not(.bar) input'),step=panel.locator('button[title="F11"]')
            await panel.locator('button[title="Ctrl+G"]').focus();await page.keyboard.press('Control+f')
            await search.waitFor({state:'visible'})
            let at=commands.length
            const controls=()=>commands.slice(at).flatMap(c=>c[0]==='pause'?[[c[0],c[1]]]:
              c[0]==='debug'&&c[2]==='step'?[['step']]:c[0]==='debug'&&c[3]==='run'?[['run',c[4]]]:[])
            const until=async(predicate,message)=>{
              for(let i=0;i<200;i++){if(await predicate())return;await wait(10)}
              assert.fail(message)
            }
            for(const field of [address,query]){
              await field.focus();await field.fill('');at=commands.length
              await page.keyboard.type('1A');assert.equal(await field.inputValue(),'1A')
              // Running-state guard is independent of input focus.
              await until(()=>step.isDisabled(),'step must be disabled while running')
              for(const key of ['F10','F11','Shift+F11'])await page.keyboard.press(key)
              await wait(80);assert.deepEqual(controls(),[])
              await page.keyboard.press('F5')
              await until(()=>controls().length===1,'F5 from focused Code input must pause')
              await until(()=>step.isEnabled(),'paused Code must enable stepping')
              // Composing text belongs to the IME, not the debugger shortcuts.
              assert.deepEqual(await field.evaluate(n=>['F5','F10','F11'].map(key=>n.dispatchEvent(
                new KeyboardEvent('keydown',{key,bubbles:true,cancelable:true,isComposing:true})))),[true,true,true])
              await wait(80);assert.deepEqual(controls(),[['pause',true]])
              await page.keyboard.press('F10')
              await until(()=>controls().length===2,'F10 from focused Code input must step over')
              await until(()=>step.isEnabled(),'step-over must complete')
              await page.keyboard.press('F11')
              await until(()=>controls().length===3,'F11 from focused Code input must step into')
              await until(()=>step.isEnabled(),'step must complete')
              await page.keyboard.press('Shift+F11')
              await until(()=>controls().length===4,'Shift+F11 from focused Code input must step out')
              await until(()=>step.isEnabled(),'step-out must complete')
              // Holding the shortcut cannot create a second step after its first reply.
              await page.keyboard.down('F11')
              try{
                await until(()=>controls().length===5,'initial F11 keydown must step')
                await until(()=>step.isEnabled(),'initial F11 must complete')
                await page.keyboard.down('F11');await wait(80)
                assert.equal(controls().length,5)
              }finally{await page.keyboard.up('F11')}
              await page.keyboard.press('F5')
              await until(()=>controls().length===6,'F5 from focused Code input must resume')
              await until(()=>step.isDisabled(),'running Code must disable stepping')
              assert.deepEqual(controls(),[['pause',true],['run','over'],['step'],['run','out'],['step'],['pause',false]])
              assert.equal(await field.evaluate(n=>document.activeElement===n),true)
              assert.equal(await field.inputValue(),'1A')
              assert.deepEqual(commands.slice(at).filter(c=>c[0]==='key'),[])
            }
            await page.keyboard.press('Escape');await search.waitFor({state:'hidden'})
            // Neither the calculator nor a different debugger tab is the Code window.
            await el('.device-bar button').first().focus();at=commands.length
            await page.keyboard.press('F5');await wait(80);assert.deepEqual(controls(),[])
            if(detached){
              await tab('Ram');await el('#panel-Ram .bar form input').first().focus();at=commands.length
              await page.keyboard.press('F5');await wait(80);assert.deepEqual(controls(),[])
            }
          }finally{
            if(paused){paused=false;revision++;await frame()}
            if(detached)await click(floating('code').locator('.close-panel'))
          }
        })
        await check('compact dock selection survives floating focus and reload',async()=>{
          await page.setViewportSize({width:1100,height:700});await reset();await maximize()
          await tab('watch');await tab('code')
          await pick.selectOption('right');await el('.dock-divider.x').waitFor()
          await detach('Ram');assert.equal(await el('.dock-divider.x').count(),1)
          const key=await page.evaluate(()=>Object.keys(localStorage).find(k=>k.startsWith('casioemu.dock.v1.')))
          const saved=()=>page.evaluate(k=>JSON.parse(localStorage.getItem(k)),key)
          assert.equal((await saved()).tree.axis,'x')
          await page.setViewportSize({width:390,height:844});await el('.dock-divider.y').waitFor()
          assert.equal((await saved()).tree.axis,'x')
          const compact=async()=>{
            await page.evaluate(()=>{
              Object.defineProperty(visualViewport,'height',{configurable:true,value:280})
              visualViewport.dispatchEvent(new Event('resize'))
            })
            await page.waitForFunction(()=>document.querySelectorAll('.dock-picker select').length===1&&document.querySelector('.dock-host').clientHeight<307)
          }
          const expand=()=>page.evaluate(()=>{delete visualViewport.height;visualViewport.dispatchEvent(new Event('resize'))})
          await compact()
          try{
            const ram=floating('Ram'),title=ram.locator('.float-bar strong')
            await click(ram.locator('.debug-bar [aria-expanded]'))
            const b=await title.boundingBox();await drag(title,b.x+Math.min(20,b.width/2),190)
            await tab('code')
            const selected=()=>el('.dock-host [role=tab][aria-selected=true]').getAttribute('id')
            assert.equal(await selected(),'tab-code')
            await click(title)
            assert.equal(await selected(),'tab-code')
            await page.reload();await floating('Ram').waitFor();await maximize();await compact()
            assert.equal(await selected(),'tab-code')
            assert.equal((await saved()).tree.axis,'x')
          }finally{
            await expand();await page.setViewportSize({width:1100,height:700})
            await reset()
          }
        })
        await check('focused earlier window stays on top after reload',async()=>{
          await page.setViewportSize({width:1100,height:700});await reset();await maximize()
          await detach('Ram');await detach('code')
          const ram=floating('Ram'),code=floating('code')
          await click(ram.locator('.float-bar'),{position:{x:2,y:10}})
          const z=locator=>locator.evaluate(n=>Number(n.style.zIndex))
          assert.ok(await z(ram)>await z(code))
          await page.reload();await ram.waitFor();await code.waitFor()
          assert.equal(await ram.evaluate(n=>n.classList.contains('float-active')),true)
          assert.ok(await z(ram)>await z(code))
        })
        await check('partial hex leaves never write; complete byte and TI nibble advance',async()=>{
          await page.setViewportSize({width:1100,height:700});await reset();await maximize();await tab('Ram')
          const panel=el('#panel-Ram'),cell=a=>panel.locator('[data-addr="'+a+'"]')
          const at=()=>commands.filter(c=>c[3]==='poke').map(c=>c.slice(4))
          const before=at().length,ed=panel.locator('input.hex-cell')
          const edit=async(a,value)=>{
            await click(cell(a));await page.keyboard.type(value)
            assert.equal(await ed.inputValue(),value)
          }
          await edit(ramBase+4,'A')
          await click(panel.locator('.bar form input').first())
          assert.equal(at().length,before);assert.equal(ram[4],0x11)
          for(const [key,value] of [['ArrowRight','B'],['Tab','C'],['Enter','D'],['Escape','E']]){
            await edit(ramBase+4,value);await page.keyboard.press(key)
            assert.equal(at().length,before);assert.equal(ram[4],0x11)
          }
          await click(cell(ramBase+4));const node=await ed.elementHandle()
          await page.keyboard.type('AB')
          await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),ramBase+5)
          assert.equal(await node.evaluate(n=>n===document.activeElement),true)
          for(let i=0;i<100&&ram[4]!==0xab;i++)await wait(10)
          assert.deepEqual(at().slice(before),[['Ram',ramBase+4,0xab]])
          await node.dispose()
          await tab('WRAM')
          await click(el('#panel-WRAM [data-addr="256"]'))
          await page.keyboard.type('C')
          await page.waitForFunction(()=>document.activeElement?.dataset.addr==='257')
          for(let i=0;i<100&&wram[0]!==0xc;i++)await wait(10)
          assert.deepEqual(at().slice(before),[['Ram',ramBase+4,0xab],['WRAM',256,0xc]])
        })
        await check('fully selected clean cell tracks snapshots but a partial draft belongs to the editor',async()=>{
          await reset();await maximize();await tab('Ram')
          const cell=a=>el('#panel-Ram [data-addr="'+a+'"]'),a=ramBase+32,b=a+1
          const input=el('#panel-Ram input.hex-cell:focus')
          const text=(a,v)=>page.waitForFunction(([a,v])=>{
            const n=document.querySelector('#panel-Ram [data-addr="'+a+'"]')
            return (n instanceof HTMLInputElement?n.value:n?.textContent)===v
          },[a,v])
          ram[32]=0x22;ram[33]=0x23;await memory();await text(a,'22')
          await click(cell(a));const node=await input.elementHandle()
          assert.deepEqual(await input.evaluate(n=>[n.selectionStart,n.selectionEnd]),[0,2])
          const before=commands.filter(c=>c[3]==='poke'||c[3]==='writeBlock').length
          ram[32]=0x33;ram[33]=0x44;await memory();await text(b,'44')
          assert.equal(await input.inputValue(),'33')
          assert.equal(await node.evaluate(n=>n===document.activeElement),true)
          assert.deepEqual(await input.evaluate(n=>[n.selectionStart,n.selectionEnd]),[0,2])
          await page.keyboard.type('F')
          ram[32]=0x55;ram[33]=0x66;await memory();await text(b,'66')
          assert.equal(await input.inputValue(),'F')
          await page.keyboard.press('Escape');await text(a,'55')
          assert.equal(commands.filter(c=>c[3]==='poke'||c[3]==='writeBlock').length,before)
          await node.dispose()
        })
        const pasteText=async text=>{
          await context.grantPermissions(['clipboard-read','clipboard-write'],{origin})
          await page.evaluate(value=>navigator.clipboard.writeText(value),text)
          await page.keyboard.press('Control+v')
        }
        const writes=()=>commands.filter(c=>c[3]==='poke'||c[3]==='writeBlock').map(c=>c.slice(3))
        function panelCell(name,a){return el('#panel-'+name+' [data-addr="'+a+'"]')}
        async function go(name,a){
          await tab(name)
          const addr=el('#panel-'+name+' form input').first()
          await addr.fill(a.toString(16));await addr.press('Enter')
          await panelCell(name,a).waitFor()
          await page.waitForFunction(([name,a])=>{
            const n=document.querySelector('#panel-'+name+' [data-addr="'+a+'"]')
            return !!(n instanceof HTMLInputElement?n.value:n?.textContent)
          },[name,a])
          await click(panelCell(name,a))
        }
        await check('clipboard writes complete cells at captured addresses, preserves focus, clips only boundary and incomplete tail',async()=>{
          await reset();await maximize()
          const a=ramBase+40,before=writes().length
          await go('Ram',a)
          const input=el('#panel-Ram input.hex-cell:focus'),node=await input.elementHandle()
          await page.keyboard.type('F') // Pasting a block must not commit this partial draft.
          await pasteText('A1 B2\nC3 D')
          for(let n=0;n<100&&ram[42]!==0xc3;n++)await wait(20)
          assert.deepEqual(writes().slice(before),[['writeBlock','Ram',a,[0xa1,0xb2,0xc3]]])
          assert.deepEqual([...ram.slice(40,44)],[0xa1,0xb2,0xc3,0])
          await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),a+3)
          assert.equal(await node.evaluate(n=>n===document.activeElement),true);await node.dispose()
          await pasteText('F');await pasteText('A1 ZZ B2');await wait(80)
          assert.equal(writes().length,before+1)
          await go('WRAM',0x105);await pasteText('D E f')
          for(let n=0;n<100&&wram[7]!==15;n++)await wait(20)
          assert.deepEqual(writes().at(-1),['writeBlock','WRAM',0x105,[13,14,15]])
          await page.waitForFunction(()=>document.activeElement?.dataset.addr==='264')
          const end=ramBase+ramSize
          await go('Ram',end-2);await pasteText('01020304F')
          for(let n=0;n<100&&ram[ramSize-1]!==2;n++)await wait(20)
          assert.deepEqual(writes().at(-1),['writeBlock','Ram',end-2,[1,2]])
          assert.deepEqual([...ram.slice(-2)],[1,2])
        })
        await check('existing writeBlock limit chunks a large paste without dropping or changing any valid cell',async()=>{
          await go('All',0)
          const count=65539,before=writes().length
          const values=Array.from({length:count},(_,i)=>(i%253)+1)
          await pasteText(values.map(v=>v.toString(16).padStart(2,'0')).join('')+'F')
          for(let n=0;n<300&&writes().length<before+2;n++)await wait(20)
          const rows=writes().slice(before)
          assert.deepEqual(rows.map(c=>[c[0],c[1],c[2],c[3].length]),[['writeBlock','All',0,65536],['writeBlock','All',65536,3]])
          assert.deepEqual(rows.flatMap(c=>c[3]),values)
          assert.deepEqual([...all.slice(0,count)],values)
          assert.equal(all[count],0)
        })
        await check('Uint32 preview highlights its exact range without overwriting other memory colors',async()=>{
          await go('Ram',ramBase+2)
          const panel=el('#panel-Ram'),type=panel.locator('.preview select').first()
          await type.selectOption('Uint32')
          for(let i=0;i<4;i++)assert.equal(await panelCell('Ram',ramBase+2+i).evaluate(n=>n.classList.contains('previewed')),true)
          assert.equal(await panelCell('Ram',ramBase+6).evaluate(n=>n.classList.contains('previewed')),false)
          assert.equal(await panelCell('Ram',ramBase+2).evaluate(n=>n.classList.contains('stack-pointer')),true)
          assert.notEqual(await panelCell('Ram',ramBase+3).evaluate(n=>getComputedStyle(n).boxShadow),'none')
          await type.selectOption('Uint16')
          assert.equal(await panelCell('Ram',ramBase+4).evaluate(n=>n.classList.contains('previewed')),false)
          await click(panel.getByRole('button',{name:'Options',exact:true}))
          await panel.locator('.bar label input[type=checkbox]').nth(4).uncheck()
          assert.equal(await panel.locator('.hex-cell.previewed').count(),0)
          assert.equal(await panelCell('Ram',ramBase+2).evaluate(n=>n.classList.contains('chosen')),true)
        })
        await check('local reset immediately prevents subsequent paste blocks even before its frame arrives',async()=>{
          await go('All',0)
          const before=writes().length
          holdTool='writeBlock'
          await pasteText('B6'.repeat(65539))
          for(let n=0;n<100&&!releaseHeld;n++)await wait(20)
          assert.ok(releaseHeld)
          try{
            await tab('watch')
            const at=commands.length
            await click(el('#panel-watch .cpu-controls button').nth(2))
            for(let n=0;n<100&&!commands.slice(at).some(c=>c[0]==='reset');n++)await wait(10)
            assert.ok(commands.slice(at).some(c=>c[0]==='reset'))
          }finally{releaseHeld?.()}
          await wait(350)
          assert.equal(writes().length,before+1)
          assert.equal(await el('#panel-All').getAttribute('aria-busy'),'false')
        })
        await check('large paste pending on a disconnected window never continues on a new instance connection',async()=>{
          await go('All',0)
          const before=writes().length
          holdTool='writeBlock'
          await pasteText('A5'.repeat(65539))
          for(let n=0;n<100&&!releaseHeld;n++)await wait(20)
          assert.ok(releaseHeld)
          try{
            assert.equal(writes().length,before+1)
            await page.reload()
          }finally{releaseHeld?.()}
          await wait(350)
          assert.equal(writes().length,before+1)
        })
        await check('paste honors a paused-only editor capability',async()=>{
          caps.liveMemory=false
          try{
            paused=false;await page.reload();await el('.dock-picker select').first().waitFor()
            await reset();await maximize();await tab('Ram')
            await click(panelCell('Ram',ramBase+5))
            const before=writes().length
            assert.equal(await el('#panel-Ram input.hex-cell').evaluate(n=>n.readOnly),true)
            await pasteText('1234');await wait(80);assert.equal(writes().length,before)
            paused=true;await frame()
            await page.waitForFunction(()=>!document.querySelector('#panel-Ram input.hex-cell')?.readOnly)
            await go('Ram',ramBase+5);await pasteText('1234')
            for(let n=0;n<100&&writes().length===before;n++)await wait(20)
            assert.deepEqual(writes().at(-1),['writeBlock','Ram',ramBase+5,[0x12,0x34]])
          }finally{caps.liveMemory=true;paused=false}
        })
        assert.deepEqual(errors,[])
        continue
      }
      await page.locator('#tab-Ram').click()
      const panel=page.locator('#panel-Ram'),cell=a=>panel.locator('[data-addr="'+a+'"]')
      const expectByte=(address,text)=>page.waitForFunction(([a,v])=>{
        const el=document.querySelector('#panel-Ram [data-addr="'+a+'"]')
        return (el instanceof HTMLInputElement?el.value:el?.textContent)===v
      },[address,text])
      await cell(ramBase+16).waitFor({state:'visible'})
      await expectByte(ramBase+16,'00')
      if(process.env.RAM_UI_ONLY){
        const addressButton=panel.getByRole('button',{name:/⋯/})
        const actions=panel.locator('.memory-actions')
        // Model the OS keyboard by changing only the visual viewport when the
        // REAL text editor gains/loses focus. Never synthesize click events.
        await page.evaluate(()=>{
          const v=visualViewport
          window.fixtureFocusEvents=[]
          const resize=height=>{
            if(height)Object.defineProperty(v,'height',{configurable:true,value:height})
            else delete v.height
            v.dispatchEvent(new Event('resize'))
          }
          const editor=el=>el?.matches?.('input.hex-cell')
          for(const type of ['focusin','focusout','pointerdown','pointerup','click'])
            document.addEventListener(type,e=>{
              if(editor(e.target)||e.target?.closest?.('.mem-view')) window.fixtureFocusEvents.push([type,e.target.tagName,e.target.dataset.addr,e.target.textContent?.slice(0,24)])
              if(type==='focusin'&&editor(e.target))resize(500)
              if(type==='focusout'&&editor(e.target))resize(0)
            },true)
        })
        const height=()=>panel.locator('.virtual').evaluate(el=>el.getBoundingClientRect().height)
        await check('address button toggles an inline toolbar independently of Options',async()=>{
          const before=await height()
          assert.equal(await actions.count(),0)
          await addressButton.tap()
          assert.equal(await addressButton.getAttribute('aria-expanded'),'true')
          const bar=await actions.boundingBox(),grid=await panel.locator('.virtual').boundingBox()
          assert.ok(bar&&grid&&bar.y+bar.height<=grid.y+1&&grid.height<before)
          const options=panel.getByRole('button',{name:'Options',exact:true})
          await options.tap()
          assert.equal(await actions.isVisible(),true)
          await options.tap()
          await addressButton.tap()
          assert.equal(await addressButton.getAttribute('aria-expanded'),'false')
          assert.equal(await actions.count(),0)
          assert.equal(await height(),before)
        })
        await check('single focused editor across directions, auto-advance, Tab and physical slots',async()=>{
          await cell(ramBase+6).tap()
          const editor=await panel.locator('input.hex-cell:focus').elementHandle()
          assert.ok(editor)
          const top=await page.locator('.debug').evaluate(el=>el.getBoundingClientRect().top)
          await page.evaluate(()=>window.fixtureFocusEvents.length=0)
          const probe=[]
          for(const [key,offset] of [['ArrowRight',7],['ArrowDown',15],['ArrowLeft',14],['ArrowUp',6],['Tab',7],['Shift+Tab',6]]){
            await page.keyboard.press(key)
            await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),ramBase+offset)
            probe.push(await editor.evaluate(el=>el===document.activeElement).catch(()=>false))
          }
          await page.keyboard.type('AB')
          await expectByte(ramBase+6,'AB')
          await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),ramBase+7)
          probe.push(await editor.evaluate(el=>el===document.activeElement).catch(()=>false))
          const log=await page.evaluate(()=>window.fixtureFocusEvents)
          console.log('editor trace',JSON.stringify({same:probe,focusEvents:log.filter(e=>e[0].startsWith('focus')),top,now:await page.locator('.debug').evaluate(el=>el.getBoundingClientRect().top)}))
          assert.ok(probe.every(Boolean),'editor replaced: '+JSON.stringify(probe))
          assert.equal(log.filter(e=>e[0]==='focusout').length,0)
          assert.equal(await page.locator('.debug').evaluate(el=>el.getBoundingClientRect().top),top)
          await editor.dispose()
        })
        await check('repeated byte taps, long press and contextmenu never open address actions',async()=>{
          const before=await height()
          for(const offset of [7,7,5,5,7,7])await cell(ramBase+offset).tap()
          const editor=panel.locator('input.hex-cell:focus')
          const box=await editor.boundingBox()
          const cdp=await context.newCDPSession(page)
          try{
            await cdp.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x:box.x+box.width/2,y:box.y+box.height/2}]})
            await wait(700)
            await cdp.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]})
          }finally{await cdp.detach()}
          await cell(ramBase+7).dispatchEvent('contextmenu')
          assert.equal(await height(),before)
          await cell(ramBase+5).click({button:'right'})
          assert.equal(await editor.count(),1)
          assert.equal(await actions.count(),0)
          assert.equal(await height(),before)
        })
        await check('expanded actions keep focus and follow the selected byte without resizing',async()=>{
          await cell(ramBase+7).tap()
          await addressButton.tap()
          assert.equal(await panel.locator('input.hex-cell:focus').count(),1)
          assert.equal(await actions.isVisible(),true)
          const expanded=await height()
          await cell(ramBase+4).tap()
          await cell(ramBase+4).tap()
          await cell(ramBase+4).dispatchEvent('contextmenu')
          await page.keyboard.press('ArrowRight')
          assert.equal(await panel.locator('input.hex-cell:focus').getAttribute('data-addr'),String(ramBase+5))
          assert.equal(await height(),expanded)
          assert.equal(await actions.isVisible(),true)
          assert.ok((await addressButton.textContent()).includes((ramBase+5).toString(16).toUpperCase().padStart(5,'0')))
          await actions.getByRole('button',{name:/Code/}).tap()
          await page.locator('#panel-code').waitFor({state:'visible'})
          const jumped=()=>commands.some(m=>m[3]==='code'&&m[4]===ramBase+5&&m[5]===true)
          for(let i=0;i<100&&!jumped();i++)await wait(10)
          assert.ok(jumped())
          await page.locator('#tab-Ram').tap()
          await cell(ramBase).waitFor()
          if(await actions.isVisible())await addressButton.tap()
        })
        await check('cross-row, unread far address, actual touch and composition retain the editor',async()=>{
          await cell(ramBase+7).tap()
          const editor=await panel.locator('input.hex-cell:focus').elementHandle()
          const same=()=>editor.evaluate(el=>el===document.activeElement)
          const checkAt=async(address)=>{
            await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),address)
            assert.equal(await same(),true)
            // A far jump can focus the editor before the virtual row has data.
            await page.waitForFunction(a=>document.querySelector('[data-cell-addr="'+a+'"]')?.textContent.length>0,address)
            assert.equal(await editor.evaluate(el=>el===document.activeElement&&el.dataset.addr),String(address))
            const overlap=await editor.evaluate(el=>{
              const hidden=el.parentElement.querySelector('[data-cell-addr="'+el.dataset.addr+'"]')
              if(!hidden)return {ok:false,address:el.dataset.addr}
              const a=el.getBoundingClientRect(),b=hidden.getBoundingClientRect()
              return {ok:Math.abs(a.x-b.x)<=1&&Math.abs(a.y-b.y)<=1&&Math.abs(a.width-b.width)<=1,
                actual:a.toJSON(),slot:b.toJSON(),address:el.dataset.addr,scrollTop:el.parentElement.scrollTop,scrollLeft:el.parentElement.scrollLeft}
            })
            assert.ok(overlap.ok,'editor must exactly overlay selected byte '+JSON.stringify(overlap))
          }
          await page.keyboard.press('ArrowRight');await checkAt(ramBase+8)
          await page.keyboard.press('End');await checkAt(ramBase+ramSize-1)
          await expectByte(ramBase+ramSize-1,'00')
          await page.keyboard.press('Home');await checkAt(ramBase)
          await expectByte(ramBase,'00')
          await cell(ramBase+3).tap();await checkAt(ramBase+3)
          const before=commands.filter(m=>m[3]==='poke').length
          const cdp=await context.newCDPSession(page)
          try{
            await cdp.send('Input.imeSetComposition',{text:'A',selectionStart:1,selectionEnd:1})
            assert.equal(commands.filter(m=>m[3]==='poke').length,before)
            await cdp.send('Input.imeSetComposition',{text:'CD',selectionStart:2,selectionEnd:2})
            assert.equal(commands.filter(m=>m[3]==='poke').length,before)
            await cdp.send('Input.insertText',{text:'CD'})
            await expectByte(ramBase+3,'CD')
            await checkAt(ramBase+4)
            assert.deepEqual(commands.filter(m=>m[3]==='poke').slice(before).map(m=>m.slice(4)),[['Ram',ramBase+3,0xcd]])

            const writes=()=>commands.filter(m=>m[3]==='poke').slice(before+1).map(m=>m.slice(4))
            await cell(ramBase+3).tap();await checkAt(ramBase+3)
            await cdp.send('Input.imeSetComposition',{text:'A',selectionStart:1,selectionEnd:1})
            await cell(ramBase+5).tap()
            assert.equal(await editor.getAttribute('data-addr'),String(ramBase+3))
            assert.deepEqual(writes(),[])
            await cdp.send('Input.insertText',{text:'AB'})
            await checkAt(ramBase+5)
            await expectByte(ramBase+3,'AB')
            assert.deepEqual(writes(),[['Ram',ramBase+3,0xab]])

            await cdp.send('Input.imeSetComposition',{text:'A',selectionStart:1,selectionEnd:1})
            await cell(ramBase+6).tap()
            await cdp.send('Input.imeSetComposition',{text:'',selectionStart:0,selectionEnd:0})
            await checkAt(ramBase+6)
            assert.deepEqual(writes(),[['Ram',ramBase+3,0xab]])

            // Confirming one digit after a touch moved to another cell must
            // discard that incomplete byte, not silently write 0Dh.
            await cdp.send('Input.imeSetComposition',{text:'D',selectionStart:1,selectionEnd:1})
            await cell(ramBase+7).tap()
            await cdp.send('Input.insertText',{text:'D'})
            await checkAt(ramBase+7)
            assert.deepEqual(writes(),[['Ram',ramBase+3,0xab]])
          }finally{await cdp.detach()}
          await page.keyboard.press('Escape')
          assert.equal(await same(),false)
          assert.equal(await panel.locator('input.hex-cell:focus').count(),0)
          await editor.dispose()
        })
        await page.keyboard.press('Escape')
        await check('touch clipboard, live clean selection and preview range on the shared memory editor',async()=>{
          await context.grantPermissions(['clipboard-read','clipboard-write'],{origin})
          await cell(ramBase+4).tap()
          const input=panel.locator('input.hex-cell:focus'),node=await input.elementHandle()
          const before=commands.filter(m=>m[3]==='poke'||m[3]==='writeBlock').length
          await page.evaluate(()=>navigator.clipboard.writeText('A1 B2 C'))
          await page.keyboard.press('Control+v')
          await expectByte(ramBase+4,'A1');await expectByte(ramBase+5,'B2')
          await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),ramBase+6)
          assert.equal(await node.evaluate(n=>n===document.activeElement),true)
          ram[6]=0x45;await memory();await expectByte(ramBase+6,'45')
          await page.keyboard.type('F')
          ram[6]=0x46;ram[5]=0x66;await memory();await expectByte(ramBase+5,'66')
          assert.equal(await input.inputValue(),'F')
          await page.keyboard.press('Escape');await expectByte(ramBase+6,'46')
          assert.deepEqual(commands.filter(m=>m[3]==='poke'||m[3]==='writeBlock').slice(before).map(m=>m.slice(3)),
            [['writeBlock','Ram',ramBase+4,[0xa1,0xb2]]])
          await node.dispose()
          await cell(ramBase+4).tap()
          const preview=panel.locator('.preview select').first()
          await preview.selectOption('Uint32')
          for(let i=0;i<4;i++)assert.equal(await cell(ramBase+4+i).evaluate(n=>n.classList.contains('previewed')),true)
          await preview.selectOption('Uint8')
          assert.equal(await cell(ramBase+5).evaluate(n=>n.classList.contains('previewed')),false)
          await page.keyboard.press('Escape')
          assert.equal(await panel.locator('input.hex-cell:focus').count(),0)
        })
        await check('memory display preferences survive reopen/reload, scoped to space and stack',async()=>{
          const opt=async scope=>{const b=scope.getByRole('button',{name:'Options',exact:true});await b.tap()}
          const columns=scope=>scope.locator('.bar:not(.preview) select').first()
          const labels=scope=>scope.locator('.bar label input[type=checkbox]')
          const preview=scope=>scope.locator('.preview')
          const openRam=async()=>{await page.locator('#tab-Ram').tap();await cell(ramBase).waitFor()}
          const reopen=async()=>{
            if(wasm){await page.reload();await openRam()}
            else{
              await page.locator('.debug-bar .close-panel').tap()
              await page.locator('aside.debug').waitFor({state:'hidden'})
              await page.locator('.device-menu').tap()
              await page.locator('.device-shell .menu button[aria-expanded]').tap()
              await openRam()
            }
          }
          await opt(panel)
          assert.equal(await columns(panel).inputValue(),'8')
          await columns(panel).selectOption('12')
          await labels(panel).nth(0).check()
          await labels(panel).nth(1).check()
          await labels(panel).nth(2).uncheck()
          await labels(panel).nth(3).uncheck()
          await preview(panel).locator('select').first().selectOption('Uint32')
          await preview(panel).locator('select').last().selectOption('false')
          await labels(panel).nth(4).uncheck()
          const stored=await page.evaluate(()=>Object.fromEntries(Object.entries(localStorage).filter(([k])=>k.startsWith('casioemu.debug.memory.Ram.')).map(([k,v])=>[k.split('.').at(-1),v])))
          assert.deepEqual(stored,{cols:'12',ascii:'true',hexii:'true',grey:'false',upper:'false',type:'Uint32',little:'false',preview:'false'})
          await page.locator('#tab-Rom').tap()
          const rom=page.locator('#panel-Rom')
          await opt(rom);assert.equal(await columns(rom).inputValue(),'8')
          await columns(rom).selectOption('10')
          await page.locator('#tab-watch').tap()
          await page.locator('#panel-watch summary').filter({hasText:'Stack View Range'}).tap()
          const stack=page.locator('#panel-watch .watch-more .mem-view')
          await opt(stack);assert.equal(await columns(stack).inputValue(),'8')
          await columns(stack).selectOption('6')
          await reopen();await opt(panel)
          assert.equal(await columns(panel).inputValue(),'12')
          assert.deepEqual(await labels(panel).evaluateAll(els=>els.map(el=>el.checked)),[true,true,false,false,false])
          assert.equal(await preview(panel).isVisible(),false)
          await labels(panel).nth(4).check()
          assert.deepEqual(await preview(panel).locator('select').evaluateAll(els=>els.map(el=>el.value)),['Uint32','false'])
          await page.locator('#tab-Rom').tap();await opt(rom);assert.equal(await columns(rom).inputValue(),'10')
          await page.locator('#tab-watch').tap();await page.locator('#panel-watch summary').filter({hasText:'Stack View Range'}).tap()
          await opt(stack);assert.equal(await columns(stack).inputValue(),'6')
          await page.evaluate(()=>{const root='casioemu.debug.memory.Ram.';for(const [k,v] of Object.entries({cols:'99',ascii:'invalid',hexii:'invalid',grey:'invalid',upper:'invalid',preview:'invalid',type:'invalid',little:'invalid'}))localStorage.setItem(root+k,v)})
          await reopen();await opt(panel)
          assert.equal(await columns(panel).inputValue(),'8')
          assert.deepEqual(await labels(panel).evaluateAll(els=>els.map(el=>el.checked)),[false,false,true,true,true])
          assert.deepEqual(await preview(panel).locator('select').evaluateAll(els=>els.map(el=>el.value)),['Uint8','true'])
        })
        assert.deepEqual(errors,[])
        continue
      }
      const visual=a=>cell(a).evaluate(el=>{
        const s=getComputedStyle(el)
        return {color:s.color,background:s.backgroundColor,outline:s.outlineStyle,outlineWidth:s.outlineWidth,title:el.title,
          value:el instanceof HTMLInputElement?el.value:el.textContent,changed:el.classList.contains('changed'),sp:el.classList.contains('stack-pointer')}
      })
      await check('zero dim on named span (light and dark)',async()=>{
        for(const theme of ['light','dark']){
          await page.evaluate(value=>document.documentElement.dataset.theme=value,theme)
          assert.equal((await visual(ramBase+1)).color,(await visual(ramBase+16)).color)
          assert.notEqual((await visual(ramBase+1)).background,(await visual(ramBase+16)).background)
        }
        await page.evaluate(()=>document.documentElement.dataset.theme='light')
      })
      ram.fill(17);ram[4]=0
      await memory()
      await page.waitForFunction(a=>document.querySelector('[data-addr="'+a+'"]')?.classList.contains('changed'),ramBase+4)
      await check('write heat and distinct SP under mass updates',async()=>{
        const stack=await visual(sp),input=await visual(cursor),zero=await visual(ramBase+4),nonzero=await visual(ramBase+5)
        assert.equal(zero.value,'00');assert.notEqual(zero.color,nonzero.color)
        assert.ok(stack.changed&&input.changed&&stack.sp&&!input.sp)
        assert.equal(stack.outline,'solid');assert.equal(stack.outlineWidth,'2px')
        assert.notEqual(stack.outline,input.outline)
      })
      paused=true;revision++;await frame()
      await check('heat expires while paused with no subsequent memory packets',async()=>{
        await page.waitForFunction(()=>!document.querySelector('#panel-Ram .hex-cell.changed'),null,{timeout:2200})
        assert.ok((await visual(sp)).sp)
      })
      cursor=sp
      await memory()
      await check('coincident SP and cursor retain both markers',async()=>{
        await page.waitForFunction(a=>document.querySelector('[data-addr="'+a+'"]')?.title.includes('▏'),sp)
        assert.match((await visual(sp)).title,/SP.*▏/)
      })
      await check('live editing and navigation retain exact byte/address',async()=>{
        const target=cell(ramBase+6)
        assert.ok(await panel.locator('button.hex-cell').count()>0)
        await target.click()
        const node=await target.elementHandle()
        assert.equal(await panel.locator('input.hex-cell').count(),1)
        await page.keyboard.type('A')
        ram[8]=19;await memory()
        await expectByte(ramBase+8,'13')
        assert.equal(await target.inputValue(),'A')
        assert.equal(await node.evaluate(el=>el===document.activeElement),true)
        await page.keyboard.type('B')
        await expectByte(ramBase+6,'AB')
        assert.ok(commands.some(m=>m[3]==='poke'&&m[5]===ramBase+6&&m[6]===0xab))
        await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),ramBase+7)
        for(const [key,offset] of [['Tab',8],['Shift+Tab',7],['ArrowLeft',6],['ArrowRight',7]]){
          await page.keyboard.press(key)
          await page.waitForFunction(a=>document.activeElement?.matches('input.hex-cell')&&document.activeElement.dataset.addr===String(a),ramBase+offset)
        }
        const address=panel.locator('.bar form input').first()
        await address.fill('9500');await address.press('Enter')
        const distant=cell(0x9500)
        await expectByte(0x9500,'11')
        await distant.click();await page.keyboard.type('CD')
        await expectByte(0x9500,'CD')
        assert.ok(commands.some(m=>m[3]==='poke'&&m[5]===0x9500&&m[6]===0xcd))
        await node.dispose()
      })
      await check('fixed-height memory slots, Home/End and keyboard scrolling',async()=>{
        const grid=panel.locator('.virtual'),inputs=grid.locator('[data-cell-addr]')
        await grid.press('Home')
        await cell(ramBase).waitFor()
        const before=await inputs.first().elementHandle(),count=await inputs.count()
        const y=await before.evaluate(el=>el.getBoundingClientRect().y)
        const columns=await grid.locator('.mem-row').first().locator('.hex-cell').count()
        assert.equal(columns,native?8:16)
        await grid.press('ArrowDown')
        await page.waitForFunction(a=>Number(document.querySelector('#panel-Ram .virtual [data-cell-addr]')?.dataset.cellAddr)===a,ramBase+columns)
        assert.equal(await inputs.count(),count)
        assert.equal(await before.evaluate(el=>el===document.querySelector('#panel-Ram .virtual [data-cell-addr]')),true)
        assert.equal((await inputs.first().boundingBox()).y,y)
        await grid.press('End')
        await expectByte(ramBase+ramSize-1,'11')
        await grid.press('Home')
        await cell(ramBase).waitFor()
        await before.dispose()
      })
      // Optional measured A/B workload: actual production component rendering
      // with 60 LCD/60 memory updates/s, not an Android performance claim.
      if(process.env.DEBUGGER_BENCH==='1'&&!native){
        const address=panel.locator('.bar form input').first()
        await address.fill('9000');await address.press('Enter')
        await cell(ramBase).waitFor()
        paused=false;await frame();await wait(200)
        for(const sparse of [true,false]){
          await page.evaluate(a=>{
            const samples=[],values=new Set();let last=performance.now()
            window.measure={samples,values,live:true}
            function tick(now){if(!window.measure.live)return;samples.push(now-last);last=now
              const cell=document.querySelector('[data-addr="'+a+'"]')
              values.add(cell instanceof HTMLInputElement?cell.value:cell?.textContent);requestAnimationFrame(tick)}
            requestAnimationFrame(tick)
          },ramBase)
          const begin=performance.now()
          for(let i=0;i<120;i++){
            if(sparse)ram[0]=i+1;else ram.fill(i+1)
            await memory()
            await frame();await wait(Math.max(0,begin+(i+1)*1000/60-performance.now()))
          }
          await wait(100)
          const result=await page.evaluate(()=>{
            const m=window.measure;m.live=false;m.samples.sort((a,b)=>a-b)
            return {raf:m.samples.length,p95:m.samples[Math.floor(m.samples.length*.95)],max:m.samples.at(-1),distinct:m.values.size,
              cells:document.querySelectorAll('#panel-Ram .hex-cell').length}
          })
          console.log('BENCH',sparse?'sparse':'full',JSON.stringify(result),'elapsed',Math.round(performance.now()-begin))
        }
      }
      await page.locator('#tab-code').click()
      const code=page.locator('#panel-code'),row=a=>code.locator('.op-line').filter({has:page.getByText(a.toString(16).toUpperCase().padStart(5,'0'),{exact:true})})
      // A destination can already be visible before its jump completes.
      // Read the selected address and label together before a slot is reused.
      const selectedLabel=async a=>{
        const snapshot=await page.waitForFunction(address=>{
          const el=document.querySelector('#panel-code .op-line.chosen')
          if(el?.querySelector('b')?.textContent===address)return {label:el.previousElementSibling?.textContent}
        },a.toString(16).toUpperCase().padStart(5,'0'))
        try{return (await snapshot.jsonValue()).label}finally{await snapshot.dispose()}
      }
      const go=async a=>{
        const address=code.locator('.bar form input').first()
        await address.fill(a.toString(16));await address.press('Enter')
        return selectedLabel(a)
      }
      await go(pc)
      await check('separate complete custom/auto labels and untruncated operand',async()=>{
        const entry=row(pc)
        const layout=await entry.evaluate(el=>{
          const l=el.previousElementSibling,code=el.querySelector('code')
          return {label:l?.textContent,independent:l?.classList.contains('op-label'),above:l?.getBoundingClientRect().bottom<=el.getBoundingClientRect().top+1,
            text:code.textContent,width:code.clientWidth,scroll:code.scrollWidth,clip:getComputedStyle(code).textOverflow}
        })
        assert.equal(layout.label,custom+':');assert.ok(layout.independent&&layout.above)
        assert.ok(layout.text.includes(longLabel))
        assert.ok(layout.scroll<=layout.width+1&&layout.clip!=='ellipsis')
        assert.equal(await go(68),local+':')
      })
      await check('repeated address jumps stay visible after dense label paging',async()=>{
        for(const address of [80,64,84,4000,64,76,84]){
          await go(address)
          const selected=row(address)
          await page.waitForFunction(a=>document.querySelector('#panel-code .op-line.chosen b')?.textContent===a,address.toString(16).toUpperCase().padStart(5,'0'))
          await wait(220) // let the asynchronous overlapping page prefetch settle
          assert.ok(await selected.evaluate(el=>{
            const r=el.getBoundingClientRect(),v=el.closest('.virtual-window').getBoundingClientRect()
            return el.classList.contains('chosen')&&r.top>=v.top-1&&r.bottom<=v.bottom+1
          }),'selected destination moved out of view: '+address)
        }
      })
      await check('long label target, real horizontal access, jump, BP toggle and End',async()=>{
        await go(pc)
        const entry=row(pc)
        const view=code.locator('.virtual-window')
        const before=await entry.locator('code').evaluate(el=>{const r=el.getBoundingClientRect(),v=el.closest('.virtual-window').getBoundingClientRect();return {right:r.right,view:v.right}})
        if(before.right>before.view){
          await view.evaluate(el=>el.scrollLeft=el.scrollWidth)
          const after=await entry.locator('code').evaluate(el=>{const r=el.getBoundingClientRect(),v=el.closest('.virtual-window').getBoundingClientRect();return {right:r.right,view:v.right}})
          assert.ok(after.right<=after.view+1,'end of long operand cannot be reached by scrolling')
          await view.evaluate(el=>el.scrollLeft=0)
        }
        await entry.getByRole('button',{name:'↗ '+longLabel,exact:true}).click()
        assert.equal(await selectedLabel(84),longLabel+':')
        const target=row(84)
        await target.getByRole('button',{name:'BP 00054'}).click()
        await target.locator('.dot').waitFor()
        await target.locator('.dot').click()
        await target.locator('.dot').waitFor({state:'hidden'})
        await code.locator('.virtual').press('End')
        const final=await page.waitForFunction(n=>{
          const el=Array.from(document.querySelectorAll('#panel-code .op-line')).at(-1)
          // End first moves the virtual slots, then fetches the final page.
          if(el?.querySelector('b')?.textContent===((n-1)*2).toString(16).toUpperCase().padStart(5,'0'))
            return {index:el.dataset.line,label:el.previousElementSibling?.textContent}
        },total)
        assert.deepEqual(await final.jsonValue(),{index:String(total-1),label:'last_label:'})
        await final.dispose()
      })
      await check('bounded labels, hidden list release and filter persistence',async()=>{
        await page.locator('#tab-labels').click()
        const labels=page.locator('#panel-labels')
        await labels.locator('.addr').first().waitFor()
        assert.ok(await labels.locator('.addr').count()<150)
        assert.equal(await panel.locator('.hex-cell').count(),0)
        assert.equal(await code.locator('.op-line').count(),0)
        const filter=labels.locator('input')
        await filter.fill('test_label_1999')
        await labels.getByText('test_label_1999',{exact:true}).waitFor()
        await page.locator('#tab-Ram').click()
        assert.equal(await labels.locator('.addr').count(),0)
        await page.locator('#tab-labels').click()
        assert.equal(await filter.inputValue(),'test_label_1999')
        await labels.getByText('test_label_1999',{exact:true}).waitFor()
      })
      if(native)await check('IME resize preserves calculator geometry and visible debugger controls',async()=>{
        // A virtual keyboard changes the visual viewport only. Keep the
        // layout viewport intact just like interactive-widget=resizes-visual.
        const keyboard=height=>page.evaluate(h=>{
          const v=window.visualViewport
          if(h)Object.defineProperty(v,'height',{configurable:true,value:h})
          else delete v.height
          v.dispatchEvent(new Event('resize'))
        },height)
        const machine=page.locator('.machine'),filter=page.locator('#panel-labels input')
        await page.locator('#tab-Ram').click()
        const last=panel.locator('.mem-row').last().locator('button.hex-cell:enabled').first()
        await last.click()
        const editor=await panel.locator('input.hex-cell:focus').elementHandle()
        const initial=await machine.boundingBox()
        for(const h of [500,450,0]){
          await keyboard(h)
          await page.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))))
          assert.ok(await editor.evaluate(el=>el===document.activeElement&&el.getBoundingClientRect().bottom<=visualViewport.height+1))
          assert.deepEqual(await machine.boundingBox(),initial)
        }
        await editor.dispose()
        await page.locator('#tab-labels').click()
        for(let i=0;i<2;i++){
          if(i){
            await page.locator('.toggle-dock').click()
            // Wait for the stage ResizeObserver before sampling the docked baseline.
            await page.waitForFunction(()=>{
              const stage=document.querySelector('.stage'),machine=document.querySelector('.machine')
              const expected=Math.min(stage.clientWidth,stage.clientHeight*parseFloat(machine.style.aspectRatio))
              return expected>0&&Math.abs(machine.offsetWidth-expected)<=2
            })
          }
          await filter.focus()
          const before=await machine.boundingBox()
          assert.ok(before?.width&&before.height)
          for(const h of [560,350]){
            await keyboard(h)
            await page.waitForFunction(limit=>document.querySelector('.debug').getBoundingClientRect().bottom<=limit+1,h)
            assert.deepEqual(await machine.boundingBox(),before)
            const input=await filter.boundingBox()
            assert.ok(input.y>=0&&input.y+input.height<=h)
          }
          await keyboard(0)
          assert.deepEqual(await machine.boundingBox(),before)
        }
      })
      if(native)await check('release the code cache only on panel close',async()=>{
        assert.equal(commands.filter(m=>m[3]==='releaseCode').length,0)
        await page.locator('.debug-bar .close-panel').click()
        await page.locator('aside.debug').waitFor({state:'hidden'})
        assert.equal(commands.filter(m=>m[3]==='releaseCode').length,1)
      })
      if(native)await check('closed embedded Code panel cannot reacquire its decoded cache from a late reply',async()=>{
        const reopen=async()=>{
          await page.locator('.device-menu').click()
          await page.locator('.device-shell .menu button[aria-expanded]').click()
          await page.locator('#tab-code').click()
          await page.locator('#panel-code .op-line').first().waitFor()
        }
        const delayed=async(tool,button)=>{
          await reopen()
          // Let the initial Code page requests settle. Then delay a real directed
          // reply until after the actual panel has been closed/released.
          await wait(200)
          holdTool=tool
          await button().click()
          for(let i=0;i<100&&!releaseHeld;i++)await wait(10)
          assert.ok(releaseHeld,'fixture did not receive the directed '+tool+' request')
          const before=commands.filter(m=>m[3]==='releaseCode').length
          try{
            await page.locator('.debug-bar .close-panel').click()
            await page.locator('aside.debug').waitFor({state:'hidden'})
            for(let i=0;i<100&&commands.filter(m=>m[3]==='releaseCode').length===before;i++)await wait(10)
            assert.equal(commands.filter(m=>m[3]==='releaseCode').length,before+1)
          } finally {releaseHeld?.()}
          await wait(350)
          const release=commands.findLastIndex(m=>m[3]==='releaseCode')
          return commands.slice(release+1).filter(m=>['code','find','export'].includes(m[3])).map(m=>m[3])
        }
        const lateFollow=await delayed('watch',()=>page.locator('#panel-code button[title="Ctrl+G"]'))
        const lateExport=await delayed('export',()=>page.locator('#panel-code').getByRole('button',{name:/export/i}))
        assert.deepEqual({lateFollow,lateExport},{lateFollow:[],lateExport:[]})
      })
      assert.deepEqual(errors,[])
    }catch(e){failures.push(label+': '+e.stack);console.log('FIXTURE FAILURE',label,errors,commands.slice(0,12),await page?.locator('body').innerText().catch(()=>''))}
    finally{await context.close()}
  }
}finally{await browser.close()}
assert.deepEqual(failures,[])
