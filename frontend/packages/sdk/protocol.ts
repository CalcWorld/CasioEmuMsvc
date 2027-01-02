import { request, nativeFileRequest } from './transport.ts'
// Native v1. Keep transport details out of the Vue components.
export const wire = {
  version:1, slots:32, maxHz:60, maxPending:32,
  commandBytes:128, maxPacketBytes:256*1024+128, snapshotLabelBytes:1024,
  model:'model', frame:'frame', debug:'debug', update:'update', key:'key', pause:'pause', reset:'reset', release:'release', subscribe:'subscribe', unsubscribe:'unsubscribe'
} as const

export type Rect = [number, number, number, number]
export type Button = [code: number, name: string, bounds: Rect, shape: string]
export type Presentation = {
  name:string, width:number, height:number, source:Rect, face:Rect, board:boolean, panelSvg?:boolean, panelRevision:string
}
export type Entry = Presentation & {
  instanceId: string|null,
  activePresentation: Presentation|null,
  version?: string | null,
  romNames?: string[],
  checksum?: {status: string, actual: number|null, expected: number|null},
  id: string, folder: string,
  hardware: number, family: string, familyOrder: number, real: boolean, state: 'off'|'starting'|'closing'|'running'
}
export type OnlineModel = Partial<Presentation> & {
  id:string, name:string, family:string, real:boolean, instanceId:string|null,
  state:Entry['state']
}
export type Buzzer = [sampleRate:number,period:number,high:number,tempo:number,audible:boolean,remainingMs:number]
export type Model = {
  panelUrl?:string
  buzzer?: boolean
  name: string, source: Rect, face: Rect, keys: Button[],
  width: number, height: number, pitch: Rect, pixel: Rect,
  icons: ([Rect, Rect, string, string] | null)[], board: boolean, panelSvg?:boolean, defs: string, ink: number[]
}
export type Frame = { seq: number, paused: boolean, pixels: Uint8Array, icons: Uint8Array, held: number[], resetId: number, revision:number }
export type Register = [name:string, value:number, writableMask:number]
export type CpuState = { error:string, paused:boolean, architecture:string, registers:Register[], data?:unknown }
export type DebugCommand = ['read'] | ['step'] | ['write',string,number]

export type Space = [name:string,base:number,size:number,bits:number,mapped:boolean]
export type DebugArchitecture = 'nX-U8'|'nX-U16'|'ePS'|'T4x'
// The core advertises the canonical program image in native PC units and
// absolute editor byte offsets. Mirrored PC ranges follow their canonical one.
export type CodeImageRange = [space:'Rom'|'Flash',code:number,memory:number,byteLength:number,addressBytes:number]
type DebugRange = [min:number,max:number]
export type DebugLimits = {
  clockExponent:DebugRange,clockHz:DebugRange,
  nx?:{threshold:DebugRange,brightness:DebugRange,brightnessScale:number,buffer:DebugRange,pd:DebugRange,irq:DebugRange},
  bitmap?:{addressMask:number,maxBytes:number},traceCapacity?:DebugRange
}
export type Capabilities = {hardware:boolean,snapshots:boolean,qr:boolean,rop:boolean,ropCompiler:boolean,variables:boolean,bitmap:boolean,calls:boolean,files:boolean,liveMemory:boolean,spaces:Space[],labels:boolean,locks:boolean,trace:boolean,advanced:boolean,unit:'word'|'byte',architecture:DebugArchitecture,codeMap:CodeImageRange[],limits:DebugLimits}
export type SymbolRow = [string,number,number,string]
export type ExecPoint = [number,boolean,number,number]
export type DataPoint = [number,boolean,boolean,boolean,boolean,number,number,number,number]
export type Hit = {pc:number,count:number,value:number|null,stack?:string,registers?:Record<string,number>}
export type PointList = {memory:DataPoint[],exec:ExecPoint[],compare:number,target:number}
export type WatchState = {sp?:number,pc:number,stack:[number,number|null,number,string,number?,number?][],reason:string,trace:boolean,
  capacity:number,mode?:string,pending?:number,instructions?:number,cycles?:number}
export type CodePage = {rows:[number,string,string,number,string,string][],index:number,total:number,breaks:ExecPoint[],pc:number,reason:string,display?:string[],scope?:[string,string]}
export type MemoryPage = {pc:number,lr?:number,data:Uint8Array,sp?:number,cursor?:number}
export type LockRow = [number,number,boolean]
type VariablePart = [address:number,value:string,hex:string]
export type Hardware = {factory_test?:boolean,cps:number,reference:boolean,threshold?:number,brightness?:number,buffer?:number,pd?:number}
export type RopPair = [address:number,data:Uint8Array]
export type RopData = {base:number,size:number,input:Uint8Array,customRevision:number,custom:[string,RopPair[]][]}
export type RopDiagnostic = {severity:'info'|'warning'|'error',line:number,message:string}
export type RopCompilerData = {source:string,bytes:Uint8Array,base:number,requestedBase:number,ok:boolean,compiled:boolean,diagnostics:RopDiagnostic[],database:boolean,databaseName:string,databaseCommands:number,databaseLabels:number}
export type Snapshot = [id:number,parent:number,label:string,time:number,rawSize:number,size:number,preview:number]
export type PluginTranslations = {locales?:Record<string,Record<string,string>>}
export type PluginTab = PluginTranslations & {id:string,title:string,renderer:string,stream?:boolean,failure?:string}
export type PluginView = {
  error?:string
  stream?:{hz:number,key:string}|null
  document?:unknown
  variables?:Record<string,unknown>
  strings?:Record<string,string>
}
export type PluginSetting = {
  type:'boolean'|'string'|'integer'|'number'|'enum',default:boolean|string|number,
  min?:number,max?:number,options?:string[]
}
export type ServerPlugin = PluginTranslations & {
  id:string,version:string,author:string,description:string,scope:'service'|'instance',
  enabled:boolean,settings:Record<string,boolean|string|number>,schema:Record<string,PluginSetting>,endpoint?:string,activePort?:number,running?:boolean,pending?:boolean,error?:string,failure?:string
}
export type DebugTools = {
  plugins:PluginTab[],plugin:PluginView,
  hardware:Hardware,configure:Hardware,reload:true,rop:RopData,ropInputAn:true,ropLoad:true,ropInject:true,ropTemplate:string,ropCustomLoad:true|{empty:true}|{line:number,expected:string},ropCustomApply:true,
  ropCompiler:RopCompilerData,ropCompilerCompile:RopCompilerData,ropCompilerDatabaseLoad:RopCompilerData,ropCompilerDatabaseLoadNamed:RopCompilerData,ropCompilerDatabaseUnload:RopCompilerData,ropCompilerClearOutput:RopCompilerData,ropCompilerInject:true,
  snapshots:Snapshot[],snapshotSave:number,snapshotLoad:true,snapshotDelete:true,snapshotPreview:Uint8Array,
  snapshotExport:number,snapshotRead:Uint8Array,snapshotChunk:number,snapshotImport:true,
  qr:{active:boolean,complete:boolean,version:number,data:Uint8Array,current:number,pages:number,partial:Uint8Array,
    lengths:number[],history:[number,number,Uint8Array][]},
  variables:{complex:boolean,rows:[string,VariablePart,VariablePart|null][]},
  bitmap:Uint8Array,
  files:{at:number,rows:[name:Uint8Array,address:number,length:number,folder:boolean,valid:boolean][]},
  calls:{epoch:number,active:boolean,full:boolean,total:number,count:number,caller:number|null,callee:number|null,rows:[number,number][]},
  callStack:string,callControl:true,
  caps:Capabilities, labels:SymbolRow[], watch:WatchState, points:PointList, hits:Hit[],
  code:CodePage, releaseCode:boolean, find:number|null, export:{text:string,total:number}, memory:MemoryPage,
  locks:LockRow[], lock:LockRow[], trace:{rows:number[][],total:number},
  run:true, poke:true, writeBlock:number, exec:true, break:true, compare:true, clear:true, record:true
}
export type LiveData = Pick<DebugTools,'watch'|'locks'|'points'|'trace'|'variables'|'bitmap'|'files'|'calls'|'qr'|'hardware'|'snapshots'|'rop'|'ropCompiler'> & {
  plugin:Record<string,unknown>,
  buzzer:Buzzer,
  cpu:Omit<CpuState,'error'>, position:Pick<MemoryPage,'pc'|'lr'>,
  memory:Omit<MemoryPage,'pc'|'lr'>
}
export type StreamArgs<K extends keyof LiveData> =
  K extends 'plugin' ? [id:string,key:string] :
  K extends 'calls' ? [pc:number|null,offset:number] :
  K extends 'bitmap'|'files' ? [address:number,count:number] :
  K extends 'memory' ? [space:string,start:number,count:number] :
  K extends 'trace' ? [offset:number] : []

// Trailing fields can be omitted by older v1 workers.
export type IncomingPacket =
  | [typeof wire.model, version:number, name:string, source:Model['source'], face:Model['face'],
     keys:Model['keys'], width:number, height:number, pitch:Model['pitch'], pixel:Model['pixel'],
     icons:Model['icons'], board:boolean, defs:string, ink:number[], features?:{subscriptions?:boolean,buzzer?:boolean,panelSvg?:boolean}]
  | [typeof wire.frame, seq:number, paused:boolean, pixels:Frame['pixels'], icons:Frame['icons'],
     held:number[], resetId:number, revision?:number]
  | [typeof wire.debug, id:number, error:string, paused:boolean, architecture:string,
     registers:CpuState['registers'], data?:unknown]
  | [typeof wire.update, id:number, generation:number, revision:number, error:string, value:unknown]

// DebugSession writeBlock validates this existing per-request cell limit.
export const memoryWriteBlockCells=65536
const largeTools = new Set(['plugin','snapshotChunk','writeBlock','ropInject','ropCustomLoad','ropCompilerCompile',
  'ropCompilerDatabaseLoad','ropCompilerDatabaseLoadNamed'])
export function requestLimit(op:string) {
  if (op==='snapshotSave') return wire.snapshotLabelBytes
  if (op==='ropLoad') return 2048
  return largeTools.has(op)?wire.maxPacketBytes:wire.commandBytes
}

export const routes = {
  locale:'/api/settings/locale',
  plugins:'/api/plugins',service:'/api/service',lcd:'/api/settings/lcd',lcdRates:'/api/settings/lcd/rates',diagnostics:'/api/settings/logs/export',
  catalog:'/api/local/models', refresh:'/api/local/refresh', launch:'/api/local/launch',
  importFiles:'/api/local/import-files', importPackage:'/api/local/import', exportPackage:(id:string)=>'/api/local/export/'+encodeURIComponent(id),
  cloneModel:(id:string)=>'/api/local/clone/'+encodeURIComponent(id),
  deleteModel:(id:string)=>'/api/local/models/'+encodeURIComponent(id),
  editor:(id:string)=>'/api/local/editor/'+encodeURIComponent(id),
  online:(op:string)=>'/api/online/'+op,
  instances:'/api/instances', instance:(id:string)=>'/api/instances/'+encodeURIComponent(id),
  startup:'/api/startup', update:'/api/startup/update',
  socket:(origin:string,id:string)=>origin.replace(/^http/,'ws')+'/ws?id='+encodeURIComponent(id)
} as const

export type LcdSettings={ghosting:boolean,fps:number}

export async function exportDiagnostics():Promise<Blob> {
  return (await apiFetch(routes.diagnostics)).blob()
}

export async function getLcdSettings():Promise<LcdSettings> {
  return (await apiFetch(routes.lcd)).json()
}

export async function getLcdFrameRates():Promise<number[]> {
  return (await apiFetch(routes.lcdRates)).json()
}

export async function setLcdSettings(value:LcdSettings) {
  await apiFetch(routes.lcd,{method:'PUT',headers:{'Content-Type':'application/json'},body:JSON.stringify(value)})
}

export async function listPlugins():Promise<ServerPlugin[]> {
  return (await apiFetch(routes.plugins)).json()
}

export async function configurePlugin({id,enabled,settings}:ServerPlugin) {
  await apiFetch(routes.plugins+'/'+encodeURIComponent(id),{
    method:'PUT',headers:{'Content-Type':'application/json'},body:JSON.stringify({enabled,settings})
  })
}

export class ApiError extends Error {
  status:number
  code:string
  field:string
  detail:string
  constructor(status:number,code:string,field='',detail='') {
    super(code)
    this.name='ApiError'
    this.status=status
    this.code=code
    this.field=field
    this.detail=detail
  }
}

async function checkedResponse(res:Response) {
  if(res.ok) return res
  const error=await res.json().catch(()=>null)
  const fallback=res.status===404?'not-found':res.status===401?'expired':'request'
  throw new ApiError(res.status,error?.error??fallback,error?.field,error?.detail)
}

export async function apiFetch(url:string,options?:RequestInit) {
  return checkedResponse(await request(url,options))
}

export type NativePackageSelection={kind:'native-package',token:string,name:string,size:number,encrypted:boolean}
export type PackageSelection=File|NativePackageSelection
export function isNativePackage(file:PackageSelection):file is NativePackageSelection {
  return 'kind' in file && file.kind==='native-package'
}
export async function importNativeModelFolder(signal?:AbortSignal):Promise<boolean>{
  const res=await checkedResponse(await nativeFileRequest('file-folder',{},signal))
  return res.status!==204
}
export async function pickNativePackage(signal?:AbortSignal):Promise<NativePackageSelection|undefined>{
  const res=await checkedResponse(await nativeFileRequest('file-pick',{},signal))
  if(res.status===204)return
  const value=await res.json()
  if(typeof value.token!=='string'||typeof value.name!=='string'||
      !Number.isSafeInteger(value.size)||value.size<0||typeof value.encrypted!=='boolean')
    throw Error('Invalid native file selection')
  return {...value,kind:'native-package'}
}
export async function discardNativePackage(file:PackageSelection){
  if(isNativePackage(file))await checkedResponse(await nativeFileRequest('file-release',{token:file.token}))
}
export async function saveNativePackage(id:string,name:string,password:string,signal?:AbortSignal):Promise<boolean>{
  const res=await checkedResponse(await nativeFileRequest('file-export',{model:id,name,password},signal))
  return res.status!==204
}
export async function saveNativeDiagnostics(signal?:AbortSignal):Promise<boolean>{
  const res=await checkedResponse(await nativeFileRequest('file-export',{kind:'diagnostics'},signal))
  return res.status!==204
}
export async function importModel(file:PackageSelection,password:string,signal?:AbortSignal) {
  if(isNativePackage(file)){
    await checkedResponse(await nativeFileRequest('file-import',{token:file.token,password},signal))
    return
  }
  const headers:Record<string,string>={'Content-Type':'application/octet-stream',
    'X-CasioEmu-Package-Name':file.name.replace(/\.package$/i,'').replace(/[^A-Za-z0-9_-]/g,'_').slice(0,80)}
  if(password) headers['X-CasioEmu-Package-Password']=passwordHeader(password)
  await apiFetch(routes.importPackage,{method:'POST',body:file,headers})
}

// Header values are byte strings; the package format uses UTF-8 passwords.
function passwordHeader(value:string) {
  return String.fromCharCode(...new TextEncoder().encode(value))
}
export async function exportModel(id:string,password:string) {
  const headers:Record<string,string>={}
  if(password) headers['X-CasioEmu-Package-Password']=passwordHeader(password)
  return (await apiFetch(routes.exportPackage(id),{method:'POST',headers})).blob()
}
export async function refreshModels() {
  await apiFetch(routes.refresh,{method:'POST'})
}
