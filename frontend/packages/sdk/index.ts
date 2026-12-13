import { decode, encode } from '@msgpack/msgpack'

export type Rect = [number, number, number, number]
export type Button = [code: number, name: string, bounds: Rect, shape: string]
export type Entry = {
  id: string, name: string, folder: string, width: number, height: number, source: Rect,
  hardware: number, board: boolean, real: boolean, state: 'off'|'starting'|'closing'|'running'
}
export async function catalog(): Promise<{models: Entry[], selected: string}> {
  const res = await fetch('/api/models')
  if (!res.ok) throw Error('Catalog request failed: '+res.status)
  return res.json()
}
export async function instance(id: string, start: boolean) {
  const res = await fetch('/api/instances/'+encodeURIComponent(id), {method:start?'POST':'DELETE'})
  if (!res.ok) throw Error('Instance request failed: '+res.status)
}
export type Model = {
  name: string, source: Rect, face: Rect, keys: Button[],
  width: number, height: number, pitch: Rect, pixel: Rect,
  icons: ([Rect, Rect, string, string] | null)[], board: boolean, defs: string, ink: number[]
}
export type Frame = { seq: number, paused: boolean, pixels: Uint8Array, icons: Uint8Array, held: number[], resetId: number, revision:number }
export type Register = [name:string, value:number, writableMask:number]
export type CpuState = { error:string, paused:boolean, architecture:string, registers:Register[], data?:unknown }
export type DebugCommand = ['read'] | ['step'] | ['write',string,number]

export type Space = [name:string,base:number,size:number,bits:number,mapped:boolean]
export type Capabilities = {liveMemory:boolean,spaces:Space[],labels:boolean,locks:boolean,trace:boolean,advanced:boolean,unit:'word'|'byte'}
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
export type DebugTools = {
  caps:Capabilities, labels:SymbolRow[], watch:WatchState, points:PointList, hits:Hit[],
  code:CodePage, find:number|null, export:{text:string,total:number}, memory:MemoryPage,
  locks:LockRow[], lock:LockRow[], trace:{rows:number[][],total:number},
  run:true, poke:true, exec:true, break:true, compare:true, clear:true, record:true
}
type Argument = string|number|boolean

export class Client {
  private socket?: WebSocket
  private retry?: ReturnType<typeof setTimeout>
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
        this.onModel?.({ name, source, face, keys, width, height, pitch, pixel, icons, board, defs, ink } as Model)
      } else if (msg[0] === 'debug') {
        const [,id,error,paused,architecture,registers,data] = msg
        this.pending.get(id as number)?.({error,paused,architecture,registers,data} as CpuState)
      } else if (msg[0] === 'frame') {
        const [, seq, paused, pixels, icons, held, resetId, revision=0] = msg
        this.onFrame?.({ seq, paused, pixels, icons, held, resetId, revision } as Frame)
      }
    }
    ws.onclose = () => {
      this.cancelRequests()
      this.onDisconnect?.()
      this.retry = setTimeout(() => this.connect(url), 1200)
    }
  }

  close() {
    this.cancelRequests()
    clearTimeout(this.retry)
    if (this.socket) {
      this.socket.onclose = this.socket.onmessage = null
      this.socket.close()
      this.socket = undefined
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
  private request(command:Argument[]):Promise<CpuState> {
    return new Promise((resolve,reject)=>{
      if (this.socket?.readyState !== WebSocket.OPEN) return reject(Error('Disconnected'))
      const id = this.requestId = (this.requestId+1) >>> 0
      const timer = setTimeout(()=>this.pending.get(id)?.(),5000)
      this.pending.set(id,result=>{
        clearTimeout(timer)
        this.pending.delete(id)
        if (result) resolve(result)
        else reject(Error('Debug request interrupted'))
      })
      const packet=encode(['debug',id,...command])
      if (packet.byteLength>128) { this.pending.get(id)?.(); return }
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
