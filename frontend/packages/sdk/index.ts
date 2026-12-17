import { decode, encode } from '@msgpack/msgpack'

export type Rect = [number, number, number, number]
export type Button = [code: number, name: string, bounds: Rect, shape: string]
export type Entry = {
  instanceId: string|null,
  panelRevision: string,
  activePresentation: {name:string,width:number,height:number}|null,
  version?: string | null,
  checksum?: {status: string, actual: number|null, expected: number|null},
  id: string, name: string, folder: string, width: number, height: number, source: Rect,
  hardware: number, board: boolean, real: boolean, state: 'off'|'starting'|'closing'|'running'
}
export type OnlineModel = {
  id:string, name:string, family:string, real:boolean, instanceId:string|null,
  width?:number, height?:number, state:Entry['state']
}
export async function catalog(): Promise<{models: Entry[], selected: string, onlineModels?: boolean}> {
  const res = await fetch('/api/local/models')
  if (!res.ok) throw Error('Catalog request failed: '+res.status)
  return res.json()
}
export const panelUrl = (id:string) => '/api/instances/'+encodeURIComponent(id)+'/panel'
export const modelPanelUrl = (m:Entry) => '/api/local/models/'+encodeURIComponent(m.id)+'/panel?v='+encodeURIComponent(m.panelRevision)
export async function instances(): Promise<{id:string,modelId:string,online:boolean,state:Entry['state']}[]> {
  const res=await fetch('/api/instances')
  if(!res.ok) throw Error('Instance list failed: '+res.status)
  return (await res.json()).instances
}
export async function launchLocal(id:string) {
  const res=await fetch('/api/local/launch',{method:'POST',body:id})
  if(!res.ok) throw Error('Launch failed: '+res.status)
}
export async function stopInstance(id:string) {
  const res=await fetch('/api/instances/'+encodeURIComponent(id),{method:'DELETE'})
  if(!res.ok) throw Error('Stop failed: '+res.status)
  return res.status===204
}
export async function onlineRequest(op:'models'|'status'|'login'|'logout'|'address'|'launch'|'refresh',body?:string) {
  const read=op==='status'||op==='models'
  const res=await fetch('/api/online/'+op,read?{}:{method:'POST',headers:{'X-CasioEmu-Local-Manager':'1'},body})
  if(!res.ok) throw Error(res.status===401?'expired':'Online request failed: '+res.status)
  return res.status===204?null:await res.json()
}
export type Buzzer = [sampleRate:number,period:number,high:number,tempo:number,audible:boolean,remainingMs:number]
export type Model = {
  buzzer?: boolean
  name: string, source: Rect, face: Rect, keys: Button[],
  width: number, height: number, pitch: Rect, pixel: Rect,
  icons: ([Rect, Rect, string, string] | null)[], board: boolean, defs: string, ink: number[]
}
export type Frame = { seq: number, paused: boolean, pixels: Uint8Array, icons: Uint8Array, held: number[], resetId: number, revision:number }
export type Register = [name:string, value:number, writableMask:number]
export type CpuState = { error:string, paused:boolean, architecture:string, registers:Register[], data?:unknown }
export type DebugCommand = ['read'] | ['step'] | ['write',string,number]

export type Space = [name:string,base:number,size:number,bits:number,mapped:boolean]
export type Capabilities = {hardware:boolean,snapshots:boolean,qr:boolean,rop:boolean,ropCompiler:boolean,variables:boolean,bitmap:boolean,calls:boolean,files:boolean,liveMemory:boolean,spaces:Space[],labels:boolean,locks:boolean,trace:boolean,advanced:boolean,unit:'word'|'byte'}
export type SymbolRow = [string,number,number,string]
export type ExecPoint = [number,boolean,number,number]
export type DataPoint = [number,boolean,boolean,boolean,boolean,number,number,number,number]
export type Hit = {pc:number,count:number,value:number|null,stack?:string,registers?:Record<string,number>}
export type PointList = {memory:DataPoint[],exec:ExecPoint[],compare:number,target:number}
export type WatchState = {sp?:number,pc:number,stack:[number,number|null,number,string,number?,number?][],reason:string,trace:boolean,
  capacity:number,mode?:string,pending?:number,instructions?:number,cycles?:number}
export type CodePage = {rows:[number,string,string,number,string,string][],index:number,total:number,breaks:ExecPoint[],pc:number,reason:string}
export type MemoryPage = {pc:number,lr?:number,data:Uint8Array,sp?:number,cursor?:number}
export type LockRow = [number,number,boolean]
type VariablePart = [address:number,value:string,hex:string]
export type Hardware = {cps:number,reference:boolean,threshold?:number,brightness?:number,buffer?:number,pd?:number}
export type RopPair = [address:number,data:Uint8Array]
export type RopData = {base:number,size:number,input:Uint8Array,custom:[string,RopPair[]][]}
export type RopDiagnostic = {severity:'info'|'warning'|'error',line:number,message:string}
export type RopCompilerData = {source:string,bytes:Uint8Array,base:number,requestedBase:number,ok:boolean,compiled:boolean,diagnostics:RopDiagnostic[],database:boolean,databaseName:string,databaseCommands:number,databaseLabels:number}
export type Snapshot = [id:number,parent:number,label:string,time:number,rawSize:number,size:number,preview:number]
export type DebugTools = {
  hardware:Hardware,configure:Hardware,reload:true,rop:RopData,ropInputAn:true,ropLoad:true,ropInject:true,ropCustomLoad:true,ropCustomApply:true,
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
  code:CodePage, find:number|null, export:{text:string,total:number}, memory:MemoryPage,
  locks:LockRow[], lock:LockRow[], trace:{rows:number[][],total:number},
  run:true, poke:true, exec:true, break:true, compare:true, clear:true, record:true
}
export type LiveData = Pick<DebugTools,'watch'|'locks'|'points'|'trace'|'variables'|'bitmap'|'files'|'calls'|'qr'|'hardware'|'snapshots'|'rop'> & {
  buzzer:Buzzer,
  cpu:Omit<CpuState,'error'>, position:Pick<MemoryPage,'pc'|'lr'>,
  memory:Omit<MemoryPage,'pc'|'lr'>
}
export type StreamArgs<K extends keyof LiveData> =
  K extends 'calls' ? [pc:number|null,offset:number] :
  K extends 'bitmap'|'files' ? [address:number,count:number] :
  K extends 'memory' ? [space:string,start:number,count:number] :
  K extends 'trace' ? [offset:number] : []
type Stream = {generation:number, packet:unknown[], receive:(data:unknown)=>void, fail:()=>void}
type Argument = string|number|boolean|null|Uint8Array

export class Client {
  private socket?: WebSocket
  private retry?: ReturnType<typeof setTimeout>
  private streaming?:boolean
  private generation=0
  private streams=new Map<number,Stream>()
  private requestId = 0
  private pending = new Map<number,(result?:CpuState)=>void>()
  onModel?: (model: Model) => void
  onFrame?: (frame: Frame) => void
  onDisconnect?: () => void

  connect(url: string) {
    this.close()
    const ws = this.socket = new WebSocket(url)
    ws.binaryType = 'arraybuffer'
    ws.onmessage = ({ data }) => {
      const msg = decode(data) as unknown[]
      if (msg[0] === 'model') {
        const [, version, name, source, face, keys, width, height, pitch, pixel, icons, board, defs, ink] = msg
        if (version !== 1) { this.close(); this.onDisconnect?.(); return }
        const features=msg[14] as {subscriptions?:boolean,buzzer?:boolean}|undefined
        this.streaming=!!features?.subscriptions
        for(const stream of this.streams.values())this.start(stream)
        this.onModel?.({ name, source, face, keys, width, height, pitch, pixel, icons, board, defs, ink, buzzer:!!features?.buzzer } as Model)
      } else if(msg[0]==='update'){
        const [,id,generation,,error,value]=msg
        const stream=this.streams.get(id as number)
        if(stream && stream.generation===generation){
          if(error)stream.fail()
          else stream.receive(value)
        }
      } else if (msg[0] === 'debug') {
        const [,id,error,paused,architecture,registers,data] = msg
        this.pending.get(id as number)?.({error,paused,architecture,registers,data} as CpuState)
      } else if (msg[0] === 'frame') {
        const [, seq, paused, pixels, icons, held, resetId, revision=0] = msg
        this.onFrame?.({ seq, paused, pixels, icons, held, resetId, revision } as Frame)
      }
    }
    ws.onclose = () => {
      this.streaming=undefined
      this.cancelRequests()
      this.onDisconnect?.()
      this.retry = setTimeout(() => this.connect(url), 1200)
    }
  }

  close() {
    this.streaming=undefined
    this.cancelRequests()
    clearTimeout(this.retry)
    if (this.socket) {
      this.socket.onclose = this.socket.onmessage = null
      this.socket.close()
      this.socket = undefined
    }
  }

  private start(stream:Stream){
    if(this.streaming)this.send(stream.packet)
    else stream.fail()
  }
  subscribe<K extends keyof LiveData>(name:K,hz:number,args:StreamArgs<K>,
    receive:(value:LiveData[K])=>void,fail:()=>void=()=>{}){
    let id=0
    while(this.streams.has(id))id++
    if(id>=16 || !Number.isInteger(hz) || hz<1 || hz>60)throw RangeError('Invalid subscription')
    const generation=this.generation=(this.generation+1)>>>0
    const packet=['subscribe',id,generation,hz,name,...args]
    if(encode(packet).length>128)throw RangeError('Subscription too long')
    const stream:Stream={generation,packet,receive:value=>receive(value as LiveData[K]),fail}
    this.streams.set(id,stream)
    if(this.streaming!==undefined)this.start(stream)
    return ()=>{
      if(this.streams.get(id)!==stream)return
      this.streams.delete(id)
      if(this.streaming)this.send(['unsubscribe',id])
    }
  }

  private cancelRequests() {
    for (const finish of this.pending.values()) finish()
  }
  async tool<K extends keyof DebugTools>(op:K,...args:Argument[]):Promise<DebugTools[K]> {
    const reply=await this.request(['tool',op,...args])
    if (reply.error) throw Error(reply.error)
    return reply.data as DebugTools[K]
  }
  debug(...command:DebugCommand) { return this.request(command) }
  async exportSnapshots(root:number,descendants:boolean){
    const size=await this.tool('snapshotExport',root,descendants)
    const bytes=new Uint8Array(size)
    for(let offset=0;offset<size;){
      const part=await this.tool('snapshotRead',offset)
      if(!part.length)throw Error('Empty snapshot block')
      bytes.set(part,offset)
      offset+=part.length
    }
    return bytes
  }
  async importSnapshots(bytes:Uint8Array){
    if(!bytes.length || bytes.length>128*1024*1024)throw Error('invalid')
    for(let i=0;i<bytes.length;i+=262144){
      const end=Math.min(bytes.length,i+262144)
      if(await this.tool('snapshotChunk',i,bytes.subarray(i,end))!==end)throw Error('Incomplete snapshot')
    }
    await this.tool('snapshotImport',bytes.length)
  }
  private request(command:Argument[]):Promise<CpuState> {
    return new Promise((resolve,reject)=>{
      if (this.socket?.readyState !== WebSocket.OPEN) return reject(Error('Disconnected'))
      const id = this.requestId = (this.requestId+1) >>> 0
      const op=command[0]==='tool'?String(command[1]):''
      const timer = setTimeout(()=>this.pending.get(id)?.(),op.startsWith('snapshot')?30000:5000)
      this.pending.set(id,result=>{
        clearTimeout(timer)
        this.pending.delete(id)
        if (result) resolve(result)
        else reject(Error('Debug request interrupted'))
      })
      const packet=encode(['debug',id,...command])
      const limit=op==='snapshotChunk'?262144+128:op==='snapshotSave'?1024:(op==='ropInject'||op==='ropCustomLoad'||op==='ropCompilerCompile'||op==='ropCompilerDatabaseLoad'||op==='ropCompilerDatabaseLoadNamed'?262144+128:op==='ropLoad'?2048:128)
      if (packet.byteLength>limit) { this.pending.get(id)?.(); return }
      this.socket.send(packet)
    })
  }

  private send(message: unknown[]) {
    if (this.socket?.readyState === WebSocket.OPEN) this.socket.send(encode(message))
  }
  key(code: number, down: boolean) { this.send(['key', code, down]) }
  pause(paused: boolean) { this.send(['pause', paused]) }
  reset() { this.send(['reset']) }
}
