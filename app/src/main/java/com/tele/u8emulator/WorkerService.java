package com.tele.u8emulator;

import android.app.Service;
import android.content.Intent;
import android.os.*;
import android.os.Process;

/** Non-exported private process, one emulator lifetime per process. */
public final class WorkerService extends Service {
    static final int RUN=1,ABORT=2,STARTED=3,FINISHED=4;
    private boolean running;
    private final Messenger control=new Messenger(new Handler(Looper.getMainLooper(),message->{
        if(message.what==ABORT){Process.killProcess(Process.myPid());return true;}
        if(message.what!=RUN)return false;
        Bundle args=message.getData();
        args.setClassLoader(ParcelFileDescriptor.class.getClassLoader());
        ParcelFileDescriptor input=args.getParcelable("input"),output=args.getParcelable("output");
        if(running || input==null || output==null) {
            close(input);close(output);
            if(!running)Process.killProcess(Process.myPid());
            return true;
        }
        running=true;
        try {
            Message started=Message.obtain(null,STARTED);
            Bundle result=new Bundle();
            result.putLong("token",args.getLong("token"));result.putInt("pid",Process.myPid());
            started.setData(result);message.replyTo.send(started);
        }catch(RemoteException failure){close(input);close(output);Process.killProcess(Process.myPid());return true;}
        int read=input.detachFd(),write=output.detachFd();
        // The receiver thread exits on stop/EOF; native destructors persist RAM
        // and Flash before this dedicated process terminates.
        Messenger host=message.replyTo;
        new Thread(()->{
            try{
                int status=Game.nativeRunWorker(read,write,args.getByteArray("data"),args.getByteArray("internal"),
                    args.getByteArray("plugins"),args.getByteArray("id"),args.getByteArray("logs"));
                Message done=Message.obtain(null,FINISHED,status,0);
                Bundle result=new Bundle();
                result.putLong("token",args.getLong("token"));done.setData(result);
                host.send(done);
            }catch(RemoteException ignored){}
            finally{Process.killProcess(Process.myPid());}
        },"CasioEmu-worker").start();
        return true;
    }));
    private static void close(ParcelFileDescriptor fd){if(fd!=null)try{fd.close();}catch(Exception ignored){}}
    @Override public void onCreate(){super.onCreate();Game.appContext=getApplicationContext();}
    @Override public IBinder onBind(Intent intent){return control.getBinder();}
}
