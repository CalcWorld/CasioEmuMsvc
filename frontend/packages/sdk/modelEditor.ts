import type { Rect } from '.'

export type EditorKey = {kiko:number, keyname:string, rect:Rect, shape:string}
export type EditorSprite = {name:string, source:Rect, dest:Rect, shape:string}
export type EditorStatus = {name:string, index:number, byte?:number, bit?:number}
export type EditorGeneral = {
  name:string, hardware:number, interfacePath:string, romPath:string, flashPath:string,
  csrMask:number, pdValue:number, real:boolean, sampleRom:boolean, newScreen:boolean, legacyKo:boolean,
  ink:[number,number,number]
}
export type EditorModel = {
  revision:string, folder:string, board:boolean, boardSource:boolean, boardPath:string,
  general:EditorGeneral, keys:EditorKey[], sprites:EditorSprite[], status:EditorStatus[],
  defs:string, hardwareOptions:[number,string][]
}
export class ModelEditError extends Error {
  constructor(public code:string, public detail='', public field='') { super(code) }
}
const editorPath = (id:string) => '/api/local/editor/'+encodeURIComponent(id)
export const editorPanel = (id:string, revision:string) =>
  editorPath(id)+'/panel?v='+encodeURIComponent(revision)

async function responseModel(result:Response): Promise<EditorModel> {
  if (!result.ok) {
    const body=await result.json().catch(()=>({}))
    throw new ModelEditError(body.error ?? (result.status===404?'not-found':'request'),body.detail,body.field)
  }
  return result.json()
}
export async function loadEditorModel(id:string) {
  return responseModel(await fetch(editorPath(id),{headers:{'X-CasioEmu-Local-Manager':'1'}}))
}
export async function saveEditorModel(id:string, model:EditorModel) {
  const {revision,general,keys,sprites,status}=model
  return responseModel(await fetch(editorPath(id),{
    method:'PUT', headers:{'Content-Type':'application/json','X-CasioEmu-Local-Manager':'1'},
    body:JSON.stringify({revision,general,keys:keys.map(({kiko,keyname,rect})=>({kiko,keyname,rect})),
      sprites:sprites.map(({name,source,dest})=>({name,source,dest})),status:status.map(({name,index})=>({name,index}))})
  }))
}

const keysByCode:Record<string,string> = {
  Enter:'Return', Escape:'Escape', Space:'Space', PageUp:'PageUp', PageDown:'PageDown',
  ArrowLeft:'Left', ArrowRight:'Right', ArrowUp:'Up', ArrowDown:'Down',
  ShiftLeft:'Left Shift', ShiftRight:'Right Shift', ControlLeft:'Left Ctrl', ControlRight:'Right Ctrl',
  AltLeft:'Left Alt', AltRight:'Right Alt', CapsLock:'CapsLock',
  NumpadAdd:'Keypad +', NumpadSubtract:'Keypad -', NumpadMultiply:'Keypad *', NumpadDivide:'Keypad /',
  NumpadEnter:'Keypad Enter', NumpadDecimal:'Keypad .', NumpadEqual:'Keypad ='
}
export function bindingName(e:KeyboardEvent) {
  if (/^Numpad[0-9]$/.test(e.code)) return 'Keypad '+e.code.at(-1)
  if (e.code==='Unidentified' || e.key==='Dead' || e.key==='Process' || e.isComposing) return ''
  return keysByCode[e.code] ?? e.key
}
export const kikoHex = (code:number) => '0x'+Number(code).toString(16).toUpperCase().padStart(2,'0')
