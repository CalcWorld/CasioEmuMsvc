import { apiFetch, routes } from '../../sdk'
import { localBackend } from '../../sdk/transport'

export async function importModelFiles(files:File[],paths:string[]=[]){
  if(localBackend?.importModel)return localBackend.importModel(files)
  const folder=files[0].webkitRelativePath?.split('/')[0] || ''
  const manifest={folder,files:files.map((file,i)=>[
    paths[i] || file.webkitRelativePath?.split('/').slice(1).join('/') || file.name,file.size
  ])}
  const body=new Blob([JSON.stringify(manifest)+'\n',...files],{type:'application/octet-stream'})
  if(body.size>256*1024*1024)throw Error('Model too large')
  await apiFetch(routes.importFiles,{method:'POST',body})
}
