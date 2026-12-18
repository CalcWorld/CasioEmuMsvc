import {apiFetch,ApiError,managerHeaders,routes} from './protocol.ts'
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
const editorPath = routes.editor
export const editorPanel = (id:string, revision:string) =>
  editorPath(id)+'/panel?v='+encodeURIComponent(revision)

async function responseModel(request:Promise<Response>): Promise<EditorModel> {
  try { return await (await request).json() }
  catch(e) {
    if(e instanceof ApiError) throw new ModelEditError(e.code,e.detail,e.field)
    throw e
  }
}
export async function loadEditorModel(id:string) {
  return responseModel(apiFetch(editorPath(id),{headers:managerHeaders}))
}
export async function saveEditorModel(id:string, model:EditorModel) {
  const {revision,general,keys,sprites,status}=model
  return responseModel(apiFetch(editorPath(id),{
    method:'PUT', headers:{'Content-Type':'application/json',...managerHeaders},
    body:JSON.stringify({revision,general,keys:keys.map(({kiko,keyname,rect})=>({kiko,keyname,rect})),
      sprites:sprites.map(({name,source,dest})=>({name,source,dest})),status:status.map(({name,index})=>({name,index}))})
  }))
}

export { bindingName } from './input'
export const kikoHex = (code:number) => '0x'+Number(code).toString(16).toUpperCase().padStart(2,'0')
