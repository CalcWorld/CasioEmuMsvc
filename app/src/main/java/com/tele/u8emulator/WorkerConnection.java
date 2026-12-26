package com.tele.u8emulator;

import android.content.*;
import android.os.*;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** Control and descriptor exchange only. Worker traffic never uses Binder. */
final class WorkerConnection implements ServiceConnection {
    private static final Handler MAIN=new Handler(Looper.getMainLooper());
    private static volatile WorkerConnection active;
    private final long token;
    private final byte[] id,logs,data,internal,plugins;
    private final ParcelFileDescriptor input,output;
    private final Context context;
    private final CountDownLatch connected=new CountDownLatch(1);
    private final AtomicBoolean finished=new AtomicBoolean();
    private volatile boolean sent=false, bound=false, abandoned=false;
    private volatile int pid=0;
    private int exitStatus=-1; // Binder death alone carries no exit code.
    private IBinder binder;
    private Messenger remote;
    private final IBinder.DeathRecipient death=()->MAIN.post(this::gone);
    private final Messenger reply;
    private Messenger createReply(){return new Messenger(new Handler(Looper.getMainLooper(),message->{
        if(message.getData().getLong("token")!=token)return true;
        if(message.what==WorkerService.STARTED)pid=message.getData().getInt("pid");
        if(message.what==WorkerService.FINISHED)exitStatus=message.arg1;
        return true;
    }));}

    private WorkerConnection(int in,int out,long token,byte[] id,byte[] logs) throws java.io.IOException {
        this.token=token;this.id=id;this.logs=logs;context=Game.appContext;reply=createReply();
        data=Game.utf8(Game.dataDirectory.getAbsolutePath());
        internal=Game.utf8(Game.internalDirectory.getAbsolutePath());
        plugins=Game.utf8(Game.pluginDirectory.getAbsolutePath());
        input=ParcelFileDescriptor.fromFd(in);
        try{output=ParcelFileDescriptor.fromFd(out);}
        catch(java.io.IOException failure){input.close();throw failure;}
    }
    static boolean launch(int in,int out,long token,byte[] id,byte[] logs) {
        WorkerConnection value;
        try{value=new WorkerConnection(in,out,token,id,logs);}
        catch(Exception failure){return false;}
        MAIN.post(()->{
            if(value.finished.get()||value.abandoned){value.gone();return;}
            if(active!=null){value.gone();return;}
            active=value;
            try {
                value.bound=value.context.bindService(new Intent(value.context,WorkerService.class),value,Context.BIND_AUTO_CREATE);
                if(!value.bound)value.gone();
            }catch(Exception failure){value.gone();}
        });
        try {
            if(value.connected.await(8,TimeUnit.SECONDS)&&value.sent)return true;
        }catch(InterruptedException failure){Thread.currentThread().interrupt();}
        // A late ServiceConnection cannot attach a cancelled native launch.
        value.abandoned=true;
        MAIN.post(()->{if(!value.sent)value.gone();}); // If already sent, EOF will end the worker.
        return false;
    }
    static boolean idle(){return active==null;}
    static void cancel(long token) {
        MAIN.post(()->{
            WorkerConnection value=active;
            if(value==null||value.token!=token)return;
            try{if(value.remote!=null){
                value.remote.send(Message.obtain(null,WorkerService.ABORT));
                if(value.exitStatus==-1)value.exitStatus=-2;
            }else value.gone();}
            catch(RemoteException failure){value.gone();}
        });
    }
    @Override public void onServiceConnected(ComponentName name,IBinder service) {
        if(finished.get()||abandoned){gone();return;}
        binder=service;
        try {
            binder.linkToDeath(death,0);
            remote=new Messenger(service);
            Message start=Message.obtain(null,WorkerService.RUN);
            Bundle args=new Bundle();args.putParcelable("input",input);args.putParcelable("output",output);
            args.putLong("token",token);args.putByteArray("id",id);args.putByteArray("logs",logs);
            args.putByteArray("data",data);args.putByteArray("internal",internal);args.putByteArray("plugins",plugins);
            start.setData(args);start.replyTo=reply;
            remote.send(start);sent=true;
            closeDescriptors();
            connected.countDown();
        }catch(Exception failure){gone();}
    }
    @Override public void onServiceDisconnected(ComponentName name){gone();}
    @Override public void onBindingDied(ComponentName name){gone();}
    @Override public void onNullBinding(ComponentName name){gone();}
    private void closeDescriptors() {
        try{input.close();}catch(Exception ignored){}
        try{output.close();}catch(Exception ignored){}
    }
    private void gone() {
        if(!finished.compareAndSet(false,true))return;
        closeDescriptors();
        if(binder!=null)try{binder.unlinkToDeath(death,0);}catch(java.util.NoSuchElementException ignored){}
        if(bound){try{context.unbindService(this);}catch(IllegalArgumentException ignored){}bound=false;}
        if(active==this)active=null;
        connected.countDown();
        // Native instance becomes off only when the service binder dies, not
        // merely when stop was requested or its last display frame was sent.
        Game.nativeWorkerExited(token,pid,exitStatus);
    }
}
