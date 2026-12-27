import { apiFetch, panelUrl } from '../sdk'
import { panelBlobNeeded, nativeBridge, localBackend, saveAndroidFile } from '../sdk/transport'
import type {Frame,Model,Rect} from '../sdk'
import {displayRect,drawLcd,prepareSprites,statusImage} from './index'

async function image(src:string){
  const img=new Image()
  const blob=panelBlobNeeded() && src.startsWith('/api/') ? URL.createObjectURL(await (await apiFetch(src)).blob()) : undefined
  try {
    img.src=blob??src
    await img.decode()
    return img
  } finally {if(blob)URL.revokeObjectURL(blob)}
}

// Compose only the LCD bounds. Segmented machines may consist entirely of icons.
export async function prepareDisplay(m:Model,id:string){
  // A ROM-only host owns the panel. Apply its geometry to the supplied
  // frame, including historical snapshots, without sampling the live screen.
  const layout=localBackend?.display?.()
  if(layout)m={...m,...layout,board:true}
  else if(!m.panelUrl && !m.face[2])m={...m,board:true,pixel:[0,0,m.width,m.height]}
  const sprites=m.icons.some(icon=>icon && !icon[2])
    ?prepareSprites(await image(m.panelUrl??panelUrl(id)),m):[]
  const icons=await Promise.all(m.icons.map(async(icon,i)=>{
    if(!icon?.[2])return sprites[i]
    return image(statusImage(icon[2]))
  }))
  const lcd=document.createElement('canvas'),display=displayRect(m)
  lcd.width=m.board?m.width:display[2]
  lcd.height=m.board?m.height:display[3]
  const bounds:Rect[]=[display,...m.icons.flatMap(icon=>icon?[icon[1]]:[])].filter(r=>r[2]>0 && r[3]>0)
  if(!bounds.length)throw Error('Missing LCD')
  const left=Math.min(...bounds.map(r=>r[0])),top=Math.min(...bounds.map(r=>r[1]))
  const w=Math.max(...bounds.map(r=>r[0]+r[2]))-left,h=Math.max(...bounds.map(r=>r[1]+r[3]))-top
  const base=display[2]>0?m.width/display[2]:1
  return (canvas:HTMLCanvasElement,frame:Pick<Frame,'pixels'|'icons'>,scale:number,color:string)=>{
    const width=Math.max(1,Math.round(w*base*scale)),height=Math.max(1,Math.round(h*base*scale))
    if(width!==canvas.width)canvas.width=width
    if(height!==canvas.height)canvas.height=height
    const ctx=canvas.getContext('2d')!
    ctx.fillStyle=color
    ctx.fillRect(0,0,width,height)
    ctx.save()
    ctx.scale(width/w,height/h)
    ctx.translate(-left,-top)
    if(display[2] && display[3]){
      drawLcd(lcd,m,frame)
      ctx.imageSmoothingEnabled=false
      ctx.drawImage(lcd,...display)
    }
    ctx.imageSmoothingEnabled=true
    icons.forEach((icon,i)=>{
      if(!icon || !frame.icons[i])return
      ctx.globalAlpha=frame.icons[i]/255
      ctx.drawImage(icon,...m.icons[i]![1])
    })
    ctx.restore()
  }
}
export async function download(blob:Blob,name:string):Promise<boolean>{
  if(nativeBridge()?.mobile)return saveAndroidFile(blob,name)
  const a=document.createElement('a')
  a.href=URL.createObjectURL(blob)
  a.download=name
  a.click()
  setTimeout(()=>URL.revokeObjectURL(a.href),30000)
  return true
}
