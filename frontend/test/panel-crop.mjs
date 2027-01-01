// Real production Vue rendering, synthetic assets and HTTP/Android IPC messages.
// Usage: node frontend/test/panel-crop.mjs <dist> (PLAYWRIGHT/CHROMIUM optional).
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
import {resolve,extname,sep} from 'node:path'
import {deflateSync} from 'node:zlib'
import {encode,decode} from '@msgpack/msgpack'

const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT||'playwright')
const dist=resolve(process.argv[2]||'frontend/dist')
const body=[42,112,176],button=[230,35,35],outside=[239,208,18]
function crc32(bytes){
  let crc=0xffffffff
  for(const b of bytes){
    crc^=b
    for(let bit=0;bit<8;bit++)crc=(crc>>>1)^((crc&1)?0xedb88320:0)
  }
  return (crc^0xffffffff)>>>0
}
function chunk(type,data){
  const content=Buffer.concat([Buffer.from(type),data]),head=Buffer.alloc(4),tail=Buffer.alloc(4)
  head.writeUInt32BE(data.length);tail.writeUInt32BE(crc32(content))
  return Buffer.concat([head,content,tail])
}
function png(width,height,[x,y,w,h],key){
  const header=Buffer.alloc(13)
  header.writeUInt32BE(width);header.writeUInt32BE(height,4);header[8]=8;header[9]=2
  const row=width*3+1,pixels=Buffer.alloc(row*height)
  for(let j=0;j<height;j++)for(let i=0;i<width;i++){
    const inside=i>=x&&i<x+w&&j>=y&&j<y+h
    const active=inside&&i>=x+key[0]&&i<x+key[0]+key[2]&&j>=y+key[1]&&j<y+key[1]+key[3]
    pixels.set(active?button:inside?body:outside,j*row+1+i*3)
  }
  return Buffer.concat([Buffer.from([137,80,78,71,13,10,26,10]),chunk('IHDR',header),chunk('IDAT',deflateSync(pixels)),chunk('IEND',Buffer.alloc(0))])
}
const cases=[
  {name:'board PNG atlas',board:true,panelSvg:false,source:[0,0,284,597],face:[0,0,284,597],size:[284,637]},
  {name:'board PNG offset and scaled destination',board:true,panelSvg:false,source:[20,30,284,596],face:[0,0,426,894],size:[334,677]},
  {name:'board PNG full image',board:true,panelSvg:false,source:[0,0,284,597],face:[0,0,284,597],size:[284,597]},
  {name:'classic PNG atlas',board:false,panelSvg:false,source:[20,30,284,596],face:[0,0,284,596],size:[334,677]},
  {name:'board SVG, differing intrinsic size',board:true,panelSvg:true,source:[0,0,284,597],face:[0,0,284,597],size:[568,1194]},
  {name:'classic SVG, differing intrinsic size',board:false,panelSvg:true,source:[0,0,284,597],face:[0,0,284,597],size:[568,1194]},
  {name:'older v1 board SVG without flag',board:true,source:[0,0,284,597],face:[0,0,284,597],size:[568,1194]}
]
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const failures=[]
try{
for(const native of [false,true]){
  for(const fixture of cases){
    const {name,board,panelSvg,source,face,size}=fixture
    const svg=panelSvg??board
    const sourceKey=[100,500,72,18]
    const key=sourceKey.map((v,i)=>v*face[2+i%2]/source[2+i%2])
    const pixel=[20,25,1,1]
    const asset=svg?Buffer.from('<svg xmlns="http://www.w3.org/2000/svg" width="'+size[0]+'" height="'+size[1]+'" viewBox="0 0 '+source[2]+' '+source[3]+'"><rect width="100%" height="100%" fill="rgb('+body.join(',')+')"/><rect x="'+sourceKey[0]+'" y="'+sourceKey[1]+'" width="'+sourceKey[2]+'" height="'+sourceKey[3]+'" fill="rgb('+button.join(',')+')"/></svg>'):
      png(...size,source,sourceKey)
    const model={id:'1000',name,folder:'synthetic',hardware:5,real:false,state:'off',instanceId:null,activePresentation:null,
      width:face[2],height:face[3],source,face,board,panelSvg,panelRevision:'synthetic'}
    const shape=board?'<rect x="'+key[0]+'" y="'+key[1]+'" width="'+key[2]+'" height="'+key[3]+'"/>':''
    const editor={revision:'fixture',extra:[],hasJson:false,panelRevision:model.panelRevision,folder:model.folder,board,panelSvg,boardSource:board,boardPath:board?'board.svg':'',
      general:{name,hardware:5,interfacePath:svg?'face.SVG':'atlas.png',romPath:'zero.bin',flashPath:'',csrMask:15,pdValue:0,
        real:false,sampleRom:false,newScreen:false,legacyKo:false,ink:[0,0,0]},
      keys:[{kiko:17,keyname:'F8',rect:key,shape}],sprites:[{name:'rsd_interface',source,dest:face,shape:''},{name:'rsd_pixel',source:pixel,dest:pixel,shape:''}],
      status:[],defs:'',hardwareOptions:[[5,'CWII']]}
    const dirty=name==='board PNG atlas'
    const icons=dirty?[[[1,1,1,1],[20,30,2,2],'','fixture_status']]:[]
    const packets=[['model',1,name,source,face,[[17,'F8',key,shape]],1,1,pixel,pixel,icons,board,'',[0,0,0],{panelSvg}],
      ['frame',1,false,Uint8Array.of(0),dirty?Uint8Array.of(0):new Uint8Array(),[],0]].map(packet=>Buffer.from(encode(packet)))
    const responses={
      '/api/local/models':{models:[model],selected:'',modelTransfer:true,onlineModels:false},
      '/api/local/editor/1000':editor,'/api/instances':{instances:[]},
      '/api/desktop/actions':[],'/api/settings/lcd':{fps:60,ghosting:false}
    }
    const origin=native?'https://appassets.androidplatform.net':'http://127.0.0.1:8796'
    const context=await browser.newContext({viewport:{width:1120,height:850},locale:'en-US'})
    context.setDefaultTimeout(12000)
    const errors=[],keys=[]
    let start,socket
    const gate=new Promise(resolve=>start=resolve)
    const label=(native?'Android-shaped IPC':'HTTP/WS')+' '+name
    try{
      await context.exposeBinding('recordPacket',(_,payload)=>{
        const message=decode(Buffer.from(payload,'base64'))
        if(message[0]==='key')keys.push(message)
      })
      await context.addInitScript(({native,responses,packets,origin})=>{
        if(location.origin!==origin)return
        localStorage.setItem('casioemu.checkUpdates','false')
        localStorage.setItem('casioemu.stopOnClose','false')
        if(!native)return
        const bodies=new Map(),streams=new Map(),enc=new TextEncoder()
        const bytes=s=>Uint8Array.from(atob(s),c=>c.charCodeAt(0))
        const emit=data=>setTimeout(()=>window.casioAndroid.onmessage?.({data}),0)
        const next=id=>{
          const packet=streams.get(id)?.[0]
          if(packet)emit({type:'packet',id,binary:true,length:bytes(packet).length})
        }
        // The synthetic host can publish another live frame after initial attach.
        window.fixturePanelFrame=packet=>{
          const id=[...streams.keys()][0],queue=streams.get(id)
          if(!queue)throw Error('No stream')
          const waiting=queue.length;queue.push(packet);if(!waiting)next(id)
        }
        window.casioAndroid={
          onmessage:null,
          postMessage(raw){
            if(raw.startsWith('android-packet:')){
              const [,ch,seq]=raw.split(':'),id=Number(ch),packet=bytes(streams.get(id)[0])
              const data=new ArrayBuffer(packet.length+8),view=new DataView(data)
              view.setUint32(0,id,true);view.setUint32(4,Number(seq),true)
              new Uint8Array(data,8).set(packet);emit(data);return
            }
            if(!raw.startsWith('{'))return
            const message=JSON.parse(raw),{id,type,path}=message
            if(type==='request'){
              const val=responses[path]
              const data=val===undefined?new Uint8Array():enc.encode(JSON.stringify(val))
              if(data.length)bodies.set(id,{bytes:data,offset:0})
              const reply=()=>emit({type:'reply',id,status:val!==undefined?200:path==='/api/local/launch'||path.startsWith('/api/startup')?204:404,
                length:data.length,headers:{'Content-Type':'application/json'}})
              if(path==='/api/local/launch')window.resumeLaunch=reply
              else reply()
            }else if(type==='pull'){
              const b=bodies.get(id),data=b.bytes.slice(b.offset,b.offset+48*1024)
              b.offset+=data.length;if(b.offset===b.bytes.length)bodies.delete(id)
              emit({type:'chunk',id,payload:btoa(String.fromCharCode(...data))})
            }else if(type==='open'){streams.set(id,[...packets]);emit({type:'opened',id});next(id)}
            else if(type==='credit'){streams.get(id)?.shift();next(id)}
            else if(type==='close')streams.delete(id)
            else if(type==='send')void window.recordPacket(message.payload)
            else if(type==='cancel')bodies.delete(id)
          }
        }
      },{native,responses,packets:packets.map(p=>p.toString('base64')),origin})
      await context.route('**/*',async route=>{
        const {origin:host,pathname}=new URL(route.request().url())
        if(host!==origin)return route.abort()
        if(pathname==='/api/local/launch'){await gate;return route.fulfill({status:204})}
        if(pathname in responses)return route.fulfill({json:responses[pathname]})
        if(pathname.startsWith('/api/startup'))return route.fulfill({status:204})
        if(pathname.endsWith('/panel'))return route.fulfill({contentType:svg?'image/svg+xml':'image/png',body:asset})
        const file=resolve(dist,'.'+(['/','/emu/'].includes(pathname)?'/index.html':pathname))
        assert.ok(file.startsWith(dist+sep))
        const contentType={'.html':'text/html','.js':'text/javascript','.css':'text/css','.ico':'image/x-icon'}[extname(file)]||'application/octet-stream'
        try{return route.fulfill({contentType,body:await readFile(file)})}catch{return route.fulfill({status:404})}
      })
      if(!native)await context.routeWebSocket('**/ws?id=1000',ws=>{
        socket=ws
        ws.onMessage(data=>{const message=decode(data);if(message[0]==='key')keys.push(message)})
        packets.forEach(packet=>ws.send(packet))
      })
      context.on('page',page=>page.on('pageerror',e=>errors.push(e.message)))
      const page=await context.newPage()
      const problems=[]
      async function picture(page,loc,step){
        // The actual rendered screenshot, not just DOM styles, catches atlas
        // leakage, cropping of a true SVG and key/artwork misalignment.
        await loc.locator('img').first().evaluate(img=>img.decode())
        await page.evaluate(()=>new Promise(ok=>requestAnimationFrame(()=>requestAnimationFrame(ok))))
        const shot=await loc.screenshot({animations:'disabled'})
        const observed=await page.evaluate(async({png,body,button})=>{
          const img=new Image();img.src='data:image/png;base64,'+png;await img.decode()
          const c=document.createElement('canvas');c.width=img.width;c.height=img.height
          const ctx=c.getContext('2d');ctx.drawImage(img,0,0)
          const at=(x,y)=>Array.from(ctx.getImageData(Math.floor(x*c.width),Math.floor(y*c.height),1,1).data).slice(0,3)
          const pixels=ctx.getImageData(0,0,c.width,c.height).data
          let left=c.width,right=-1,top=c.height,bottom=-1
          for(let y=0;y<c.height;y++)for(let x=0;x<c.width;x++){
            const i=(y*c.width+x)*4
            if(pixels[i]>190&&pixels[i+1]<70&&pixels[i+2]<70){
              left=Math.min(left,x);right=Math.max(right,x);top=Math.min(top,y);bottom=Math.max(bottom,y)
            }
          }
          return {samples:[at(.2,.15),at(.2,.97),at(.48,(500+9)/597)],
            mark:right>=left?[(left+right+1)/(2*c.width),(top+bottom+1)/(2*c.height)]:null}
        },{png:shot.toString('base64'),body,button})
        const expected=[body,body,button],close=(a,b)=>a.every((v,i)=>Math.abs(v-b[i])<=5)
        const pass=observed.samples.every((v,i)=>close(v,expected[i]))
        if(!pass)problems.push(step+' pixels '+JSON.stringify(observed))
        console.log(pass?'PASS':'FAIL',label,step,JSON.stringify(observed.samples))
        return observed.mark
      }

      await page.goto(origin+'/')
      const card=page.locator('.cards article')
      await card.waitFor()
      await picture(page,card.locator('.photo span'),'launcher thumbnail')
      await card.locator('.model-options').click()
      await card.locator('[data-editor-open]').click()
      const preview=page.locator('.preview-machine')
      await preview.waitFor()
      await picture(page,preview,'editor face')
      await page.locator('#model-editor-tab-keys').click()
      const editorKey=preview.locator('[data-key-index="0"]')
      await editorKey.click()
      assert.equal(await editorKey.getAttribute('aria-pressed'),'true')
      await page.locator('.editor-back').click()
      await card.waitFor()
      let device=page
      if(native)await card.locator('.launch-action').click()
      else [device]=await Promise.all([page.waitForEvent('popup'),card.locator('.launch-action').click()])
      const machine=device.locator('.machine')
      await machine.waitFor()
      await picture(device,machine,'early device preview')
      assert.equal(await device.locator('.keypad').count(),0,'worker deliberately not attached yet')
      if(native){await device.waitForFunction(()=>window.resumeLaunch);await device.evaluate(()=>window.resumeLaunch())}
      else start()
      await device.locator('.keypad [data-key="17"]').waitFor()
      await device.locator('.connection-message').waitFor({state:'hidden'})
      const mark=await picture(device,machine,'connected device face')
      const imageVisible=await machine.locator('img').first().isVisible()
      if(imageVisible!==svg)problems.push('vector image visibility does not match actual artwork')
      if(mark){
        const box=await machine.boundingBox()
        await device.mouse.click(box.x+box.width*mark[0],box.y+box.height*mark[1])
        // Inspect the real serialized client output; do not click the hotspot
        // itself (that would mask a visually offset physical button).
        for(let i=0;i<20 && keys.length<2;i++)await new Promise(ok=>setTimeout(ok,30))
      }
      if(JSON.stringify(keys)!==JSON.stringify([['key',17,true],['key',17,false]]))problems.push('painted key did not produce down/up: '+JSON.stringify(keys))
      else console.log('PASS',label,'visible key produced real serialized down/up')
      if(dirty){
        // Count actual production canvas operations, not hypothetical GPU
        // allocations. Both visible alpha planes must retain exact pixels.
        await device.evaluate(()=>{
          window.planeOps={lcd:0,status:0}
          for(const key of ['putImageData','clearRect','fillRect']){
            const orig=CanvasRenderingContext2D.prototype[key]
            CanvasRenderingContext2D.prototype[key]=function(...args){
              const c=this.canvas
              if(c.matches('.machine .lcd'))window.planeOps.lcd++
              else if(c===document.querySelector('.machine canvas:last-of-type')&&key==='clearRect')
                window.planeOps.status++
              return orig.apply(this,args)
            }
          }
        })
        let seq=1
        async function frame(pixels,status){
          const packet=Buffer.from(encode(['frame',++seq,false,Uint8Array.of(pixels),Uint8Array.of(status),[],0,seq]))
          if(native)await device.evaluate(s=>window.fixturePanelFrame(s),packet.toString('base64'))
          else socket.send(packet)
          await device.waitForFunction(([p,i])=>{
            const lcd=document.querySelector('.machine .lcd'),sprite=document.querySelector('.machine canvas:last-of-type')
            return lcd.getContext('2d').getImageData(0,0,1,1).data[3]===p &&
              sprite.getContext('2d').getImageData(20,30,1,1).data[3]===i
          },[pixels,status])
        }
        await frame(255,255)
        const first=await device.evaluate(()=>({...window.planeOps}))
        for(let i=0;i<8;i++)await frame(i%2?255:0,255)
        const lcdChanged=await device.evaluate(()=>({...window.planeOps}))
        for(let i=0;i<8;i++)await frame(255,i%2?255:0)
        const statusChanged=await device.evaluate(()=>({...window.planeOps}))
        console.log('PLANES',label,JSON.stringify({first,lcdChanged,statusChanged}))
        assert.ok(lcdChanged.lcd>first.lcd&&statusChanged.status>lcdChanged.status)
        assert.equal(lcdChanged.status,first.status,'unchanged raster status cleared on an LCD-only frame')
        assert.equal(statusChanged.lcd,lcdChanged.lcd,'unchanged LCD redrawn on a status-only frame')
        console.log('PASS',label,'independent dirty planes',JSON.stringify({first,lcdChanged,statusChanged}))
      }
      assert.deepEqual(errors,[])
      if(problems.length)failures.push(label+': '+problems.join('; '))
    }catch(e){failures.push(label+': '+e.stack)}
    finally{start();await context.close()}
  }
}
}finally{await browser.close()}
assert.deepEqual(failures,[],'All panel presentations and key positions must match')
