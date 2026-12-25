package com.tele.u8emulator;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.res.AssetFileDescriptor;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.*;

/** Synthetic instrumentation-only document provider. Only the one generated
 * native round-trip package is accessible; no arbitrary paths or model data. */
public final class FixtureDocumentProvider extends ContentProvider {
    private File fixture(){return new File(getContext().getCacheDir(),"native-roundtrip.package");}
    private boolean pipe(Uri uri){return "/pipe".equals(uri.getPath());}
    private void check(Uri uri)throws FileNotFoundException{
        if(!"/file".equals(uri.getPath())&&!pipe(uri))throw new FileNotFoundException("Unknown test document");
    }
    @Override public boolean onCreate(){return true;}
    @Override public String getType(Uri uri){return "application/octet-stream";}
    @Override public Cursor query(Uri uri,String[] projection,String selection,String[] args,String sort){
        try{check(uri);}catch(FileNotFoundException missing){return null;}
        String[] columns=projection==null?new String[]{OpenableColumns.DISPLAY_NAME,OpenableColumns.SIZE}:projection;
        Object[] row=new Object[columns.length];
        for(int i=0;i<columns.length;i++){
            if(OpenableColumns.DISPLAY_NAME.equals(columns[i]))row[i]="native-roundtrip.package";
            if(OpenableColumns.SIZE.equals(columns[i])&&!pipe(uri))row[i]=fixture().length();
        }
        MatrixCursor cursor=new MatrixCursor(columns);cursor.addRow(row);return cursor;
    }
    @Override public ParcelFileDescriptor openFile(Uri uri,String mode)throws FileNotFoundException{
        check(uri);
        if(!pipe(uri))return ParcelFileDescriptor.open(fixture(),ParcelFileDescriptor.parseMode(mode));
        if(!"r".equals(mode)||!fixture().isFile())throw new FileNotFoundException("Test pipe is read-only");
        try{
            ParcelFileDescriptor[] descriptors=ParcelFileDescriptor.createReliablePipe();
            new Thread(()->{
                try(InputStream in=new FileInputStream(fixture());
                    OutputStream out=new ParcelFileDescriptor.AutoCloseOutputStream(descriptors[1])){
                    byte[] buffer=new byte[8192];int n;
                    while((n=in.read(buffer))!=-1)out.write(buffer,0,n);
                }catch(IOException ignored){}
            },"fixture-package-pipe").start();
            return descriptors[0];
        }catch(IOException failure){throw new FileNotFoundException("Cannot create test pipe");}
    }
    @Override public AssetFileDescriptor openAssetFile(Uri uri,String mode)throws FileNotFoundException{
        return new AssetFileDescriptor(openFile(uri,mode),0,
            pipe(uri)||!"r".equals(mode)?AssetFileDescriptor.UNKNOWN_LENGTH:fixture().length());
    }
    @Override public Uri insert(Uri uri,ContentValues values){throw new UnsupportedOperationException();}
    @Override public int update(Uri uri,ContentValues values,String selection,String[] args){throw new UnsupportedOperationException();}
    @Override public int delete(Uri uri,String selection,String[] args){throw new UnsupportedOperationException();}
}
