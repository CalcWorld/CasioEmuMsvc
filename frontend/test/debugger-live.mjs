// Exercise actual production Vue in Chromium, with synthetic HTTP/WebSocket
// and Android-shaped WebMessage/ArrayBuffer endpoints. No ROM or native device
// is required. node frontend/test/debugger-live.mjs <dist>
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
import {resolve,extname,sep} from 'node:path'
import {encode,decode} from '@msgpack/msgpack'
const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT||'playwright')
const dist=resolve(process.argv[2]||'frontend/dist')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const failures=[],wait=ms=>new Promise(ok=>setTimeout(ok,ms))
const ramBase=0x9000,ramSize=0x8000,total=2048
const longLabel='custom_function_name_longer_than_the_old_fixed_instruction_column_測試'
const custom='fixture_entry',local='.l_4'
const symbols=[['Ram',ramBase,16,'Named memory'],['Code',64,1,custom],['Code',84,1,longLabel]]
for(let i=0;i<2000;i++)symbols.push(['Code',512+i*2,1,'test_label_'+i])
const caps={spaces:[['Ram',ramBase,ramSize,8,true]],labels:true,liveMemory:true,unit:'byte'}
const model={id:'1000',modelId:'1000',name:'Synthetic debugger',folder:'synthetic',hardware:5,real:false,
  state:'running',online:false,instanceId:'1000',activePresentation:null,width:284,height:597,
  source:[0,0,284,597],face:[0,0,284,597],board:true,panelSvg:true,panelRevision:'fixture'}
const asset='<svg xmlns="http://www.w3.org/2000/svg" width="284" height="597"><rect width="284" height="597" fill="#608090"/></svg>'
const responses={'/api/local/models':{models:[model],selected:'',modelTransfer:true,onlineModels:false},
  '/api/instances':{instances:[model]},'/api/settings/lcd':{fps:60,ghosting:false},'/api/desktop/actions':[],
  '/api/plugins':[]}
const modelPacket=['model',1,model.name,model.source,model.face,[],1,1,[8,8,1,1],[8,8,1,1],[],true,'',[0,0,0],{subscriptions:true,panelSvg:true}]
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
  for(const native of [false,true]){
    const label=native?'Android-shaped IPC':'HTTP/WS',origin=native?'https://appassets.androidplatform.net':'http://127.0.0.1:8796'
    const context=await browser.newContext({locale:'en-US',viewport:native?{width:420,height:900}:{width:1300,height:900}})
    context.setDefaultTimeout(10000)
    const ram=new Uint8Array(ramSize);ram[4]=0x11
    let sp=ramBase+2,cursor=ramBase+3,paused=false,seq=0,revision=0,ws,page,breaks=[]
    const streams=new Map(),commands=[],errors=[]
    let holdTool,releaseHeld
    const push=async packet=>{
      const bytes=Buffer.from(encode(packet))
      if(native)await page.evaluate(b64=>window.fixturePush(b64),bytes.toString('base64'))
      else ws.send(bytes)
    }
    const frame=()=>push(['frame',++seq,paused,Uint8Array.of(seq%2?255:0),new Uint8Array(),[],0,revision])
    const registers=()=>[['PC',pc,0xffffff],['SP',sp,65535]]
    const watch=()=>({pc,sp,stack:[],reason:paused?'breakpoint':'',trace:false,capacity:256,mode:'RUN'})
    function streamData([,id,generation,,name,space,start,count]){
      const data=name==='memory'?{data:ram.slice(start-ramBase,start-ramBase+count),sp,cursor}:
        name==='position'?{pc}:name==='watch'?watch():name==='cpu'?{architecture:'nX-U16',paused,registers:registers()}:{}
      return push(['update',id,generation,revision,'',data])
    }
    async function memory(){for(const stream of streams.values())if(stream[4]==='memory')await streamData(stream)}
    async function receive(data){
      const message=decode(data),[op,id,kind,tool,...args]=message
      commands.push(message)
      if(op==='subscribe'){streams.set(id,message);await streamData(message);return}
      if(op==='unsubscribe'){streams.delete(id);return}
      if(op!=='debug')return
      let result
      if(kind==='tool'){
        if(tool==='caps')result=caps
        else if(tool==='releaseCode')result=true
        else if(tool==='plugins')result=[]
        else if(tool==='labels')result=symbols
        else if(tool==='watch')result=watch()
        else if(tool==='code')result=codePage(...args.slice(0,3),breaks)
        else if(tool==='poke'){ram[args[1]-ramBase]=args[2];revision++;result=true}
        else if(tool==='exec'){breaks=args[1]?breaks.filter(b=>b[0]!==args[0]):[[args[0],true,0,0]];revision++;result=true}
        else if(tool==='find')result=84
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
      if(tool==='poke'){await memory();await frame()}
      if(tool==='exec')await frame()
    }
    async function check(name,fn){
      try{await fn();console.log('PASS',label,name)}
      catch(e){failures.push(label+' '+name+': '+e.message);console.log('FAIL',label,name,e.message)}
    }
    try{
      await context.exposeBinding('fixtureReceive',(_,payload)=>receive(Buffer.from(payload,'base64')))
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
        if(pathname in responses)return route.fulfill({json:responses[pathname]})
        if(pathname.startsWith('/api/startup'))return route.fulfill({status:204})
        if(pathname.endsWith('/panel'))return route.fulfill({contentType:'image/svg+xml',body:asset})
        const file=resolve(dist,'.'+(['/','/emu/','/debugger/'].includes(pathname)?'/index.html':pathname))
        assert.ok(file.startsWith(dist+sep))
        const contentType={'.html':'text/html','.js':'text/javascript','.css':'text/css','.ico':'image/x-icon'}[extname(file)]||'application/octet-stream'
        try{return route.fulfill({contentType,body:await readFile(file)})}catch{return route.fulfill({status:404})}
      })
      if(!native)await context.routeWebSocket('**/ws?id=1000',socket=>{
        ws=socket;socket.onMessage(data=>receive(data).catch(e=>errors.push(String(e))))
        socket.send(Buffer.from(encode(modelPacket)));socket.send(Buffer.from(encode(['frame',0,false,Uint8Array.of(0),new Uint8Array(),[],0,0])))
      })
      page=await context.newPage()
      page.on('pageerror',e=>errors.push(e.message))
      await page.goto(origin+(native?'/emu/':'/debugger/')+'#?id=1000')
      if(native){
        await page.locator('.device-menu').click()
        await page.locator('.device-shell .menu button[aria-expanded]').click()
      }
      await page.locator('#tab-Ram').click()
      const panel=page.locator('#panel-Ram'),cell=a=>panel.locator('[data-addr="'+a+'"]')
      const expectByte=(address,text)=>page.waitForFunction(([a,v])=>{
        const el=document.querySelector('#panel-Ram [data-addr="'+a+'"]')
        return (el instanceof HTMLInputElement?el.value:el?.textContent)===v
      },[address,text])
      await cell(ramBase+16).waitFor({state:'visible'})
      await expectByte(ramBase+16,'00')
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
        const grid=panel.locator('.virtual'),inputs=grid.locator('[data-addr]')
        await grid.press('Home')
        await cell(ramBase).waitFor()
        const before=await inputs.first().elementHandle(),count=await inputs.count()
        const y=await before.evaluate(el=>el.getBoundingClientRect().y)
        const columns=await grid.locator('.mem-row').first().locator('.hex-cell').count()
        await grid.press('ArrowDown')
        await page.waitForFunction(a=>Number(document.querySelector('#panel-Ram .virtual [data-addr]')?.dataset.addr)===a,ramBase+columns)
        assert.equal(await inputs.count(),count)
        assert.equal(await before.evaluate(el=>el===document.querySelector('#panel-Ram .virtual [data-addr]')),true)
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
          if(i)await page.locator('.toggle-dock').click()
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
