package @APPLICATION_ID@;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.os.Build;
import android.os.Bundle;
import android.view.Choreographer;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import obsidian.Obsidian;

/** Experimental native Vulkan host. It is disabled unless the APK is built with OBSIDIAN. */
public final class ObsidianActivity extends Activity implements SurfaceHolder.Callback {
    private SurfaceView surface;
    private ImmersiveMode immersive;
    private boolean running;
    private boolean nativeReady;
    private final Choreographer.FrameCallback frame = new Choreographer.FrameCallback() {
        @Override public void doFrame(long time) {
            if (running) {
                Obsidian.nativeDraw();
                Choreographer.getInstance().postFrameCallback(this);
            }
        }
    };

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams attributes = getWindow().getAttributes();
            attributes.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(attributes);
        }
        try {
            Obsidian.nativeAssets(assets().getAbsolutePath());
            nativeReady=true;
        } catch (LinkageError | java.io.IOException error) {
            fallback(error.getMessage());
            return;
        }
        immersive = new ImmersiveMode(getWindow());
        surface = new SurfaceView(this);
        surface.getHolder().addCallback(this);
        surface.setOnTouchListener((view,event) -> {
            if (nativeReady && event.getActionMasked() == MotionEvent.ACTION_UP) Obsidian.nativeTouch(event.getX(),event.getY());
            return true;
        });
        setContentView(surface);
    }
    @Override protected void onResume() { super.onResume(); if(nativeReady) { immersive.restore(); running=true; Choreographer.getInstance().postFrameCallback(frame); } }
    @Override protected void onPause() { running=false; Choreographer.getInstance().removeFrameCallback(frame); super.onPause(); }
    @Override protected void onDestroy() { running=false; Choreographer.getInstance().removeFrameCallback(frame); if(nativeReady) Obsidian.nativeDestroy(); super.onDestroy(); }
    private void fallback(String error) {
        if(isFinishing()) return;
        running=false;
        Choreographer.getInstance().removeFrameCallback(frame);
        String message=error==null?"native host unavailable":error;
        Intent rust=new Intent().setClassName(this,"@APPLICATION_ID@.CinnabarActivity");
        try {
            getPackageManager().getActivityInfo(rust.getComponent(),0);
            android.widget.Toast.makeText(this,"OBSIDIAN: "+message,android.widget.Toast.LENGTH_LONG).show();
            startActivity(rust);
            finish();
        } catch (PackageManager.NameNotFoundException unavailable) {
            new android.app.AlertDialog.Builder(this).setTitle("OBSIDIAN").setMessage(message)
                .setPositiveButton("Close",(dialog,which)->finish())
                .setOnCancelListener(dialog->finish()).show();
        }
    }
    private java.io.File assets() throws java.io.IOException {
        java.io.File root=new java.io.File(getFilesDir(),"resources/obsidian");
        if(new java.io.File(root,"branding/title.png").isFile() && new java.io.File(root,"fonts/CinnanglesTen.ttf").isFile()) return root;
        copy(getAssets(),"resources/obsidian",root);
        if(!new java.io.File(root,"branding/title.png").isFile() || !new java.io.File(root,"fonts/CinnanglesTen.ttf").isFile())
            throw new java.io.IOException("missing Obsidian artwork or fonts");
        return root;
    }
    private static void copy(AssetManager assets,String path,java.io.File target) throws java.io.IOException {
        String[] children=assets.list(path);
        if(children==null || children.length==0) {
            try(java.io.InputStream source=assets.open(path); java.io.OutputStream sink=new java.io.FileOutputStream(target)) {
                byte[] buffer=new byte[32768];
                for(int count;(count=source.read(buffer))!=-1;) sink.write(buffer,0,count);
            }
            return;
        }
        if(!target.isDirectory() && !target.mkdirs()) throw new java.io.IOException("cannot create "+target);
        for(String child:children) copy(assets,path+"/"+child,new java.io.File(target,child));
    }
    private void attach(SurfaceHolder holder,int width,int height) {
        if(!nativeReady) return;
        String error=Obsidian.nativeSurface(holder.getSurface(),width,height);
        if (error!=null) fallback(error);
    }
    @Override public void surfaceCreated(SurfaceHolder holder) { attach(holder,surface.getWidth(),surface.getHeight()); }
    @Override public void surfaceChanged(SurfaceHolder holder,int format,int width,int height) { attach(holder,width,height); }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { if(nativeReady) Obsidian.nativeSurface(null,0,0); }
}
