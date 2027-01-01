import { apiFetch, routes } from '../../sdk'
import { localBackend } from '../../sdk/transport'
import { maxModelBytes } from '../../sdk/packageHeader'

export async function importModelFiles(files:File[],paths:string[]=[]){
  if(files.reduce((total,file)=>total+file.size,0)>maxModelBytes)throw Error('Model too large')
  const folder=files[0]?.webkitRelativePath?.split('/')[0] || ''
  const manifest={folder,files:files.map((file,i)=>[
    paths[i] || file.webkitRelativePath?.split('/').slice(1).join('/') || file.name,file.size
  ])}
  const header=JSON.stringify(manifest)
  if(localBackend?.importModel)return localBackend.importModel(files,header)
  const body=new Blob([header+'\n',...files],{type:'application/octet-stream'})
  if(body.size>maxModelBytes)throw Error('Model too large')
  await apiFetch(routes.importFiles,{method:'POST',body})
}
