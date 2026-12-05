package com.trebledot.stone.runtime;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorSpace;
import android.graphics.HardwareRenderer;
import android.graphics.RenderNode;
import android.hardware.HardwareBuffer;
import android.media.Image;
import android.media.ImageReader;
import android.view.Surface;

/** Image-owned GPU target, retained until its consumer finishes submitting the frame. */
final class ArtHardwareFrames implements AutoCloseable {
    ImageReader reader;
    Surface surface;
    final HardwareRenderer renderer;
    private final RenderNode content;
    private final boolean readable;
    private int width,height;
    private boolean closed;

    ArtHardwareFrames(int width,int height) {
        this(null,width,height);
    }
    ArtHardwareFrames(android.content.Context context,int width,int height) {
        this(context,width,height,false);
    }
    ArtHardwareFrames(android.content.Context context,int width,int height,boolean readback) {
        this.width=width;this.height=height;
        readable=readback || Boolean.getBoolean("stone.diagnostics");
        // A SurfaceView consumer samples the buffer. Its app-owned producer supplies CPU-write or GPU-render usage.
        // The window root owns both ends and always renders into its target.
        long usage=HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE;
        if(context!=null) usage|=HardwareBuffer.USAGE_GPU_COLOR_OUTPUT;
        if(readable) usage|=HardwareBuffer.USAGE_CPU_READ_OFTEN;
        reader=ImageReader.newInstance(width,height,1,3,usage);
        surface=reader.getSurface();
        HardwareRenderer created=null;
        RenderNode node=null;
        try {
            if(context!=null && "1".equals(System.getenv("STONE_ART_TEXTURE_VIEWS"))) {
                created=(HardwareRenderer)Class.forName("android.view.ThreadedRenderer")
                    .getMethod("create",android.content.Context.class,boolean.class,String.class)
                    .invoke(null,context,true,"Stone window");
                created.setSurface(surface);
                node=new RenderNode("Stone window content");
                node.setPosition(0,0,width,height);
                created.setContentRoot(node);
            }
        } catch(ReflectiveOperationException | RuntimeException | Error error) {
            if(created!=null) created.destroy();
            surface.release();reader.close();
            throw new IllegalStateException("Cannot create the image window renderer",error);
        }
        renderer=created;content=node;
    }
    Canvas begin() { return content!=null?content.beginRecording(width,height):surface.lockHardwareCanvas(); }
    void cancel(Canvas canvas) {
        if(content!=null) content.endRecording();
        else surface.unlockCanvasAndPost(canvas);
    }
    Image finish(Canvas canvas) {
        if(content!=null) {
            content.endRecording();
            int result=renderer.createRenderRequest().setVsyncTime(System.nanoTime()).setWaitForPresent(true).syncAndDraw();
            if((result&(HardwareRenderer.SYNC_LOST_SURFACE_REWARD_IF_FOUND|HardwareRenderer.SYNC_CONTEXT_IS_STOPPED))!=0)
                throw new IllegalStateException("Image window renderer lost its target: "+result);
        } else surface.unlockCanvasAndPost(canvas);
        for(int i=0;i<2000;i++) {
            Image image=reader.acquireLatestImage();
            if(image!=null) return image;
            try { Thread.sleep(1); }
            catch(InterruptedException error) { Thread.currentThread().interrupt();throw new IllegalStateException(error); }
        }
        throw new IllegalStateException("HWUI did not complete the GPU window frame");
    }
    void resize(int width,int height) {
        if(renderer==null) throw new IllegalStateException("Only a window renderer can replace its target");
        ImageReader next=ImageReader.newInstance(width,height,1,3,readable?0x303:0x300);
        Surface nextSurface=next.getSurface();
        try { renderer.setSurface(nextSurface); }
        catch(RuntimeException | Error error) { nextSurface.release();next.close();throw error; }
        Surface previousSurface=surface;ImageReader previousReader=reader;
        surface=nextSurface;reader=next;this.width=width;this.height=height;
        content.setPosition(0,0,width,height);
        previousSurface.release();previousReader.close();
    }
    static Bitmap wrap(Image image) {
        try(HardwareBuffer buffer=image.getHardwareBuffer()) {
            Bitmap bitmap=Bitmap.wrapHardwareBuffer(buffer,ColorSpace.get(ColorSpace.Named.SRGB));
            if(bitmap==null) throw new IllegalStateException("Cannot import a GPU SurfaceView frame into HWUI");
            return bitmap;
        }
    }
    static Bitmap readback(Image image) {
        Image.Plane plane=image.getPlanes()[0];
        java.nio.ByteBuffer rgba=plane.getBuffer();
        int width=image.getWidth(),height=image.getHeight();
        int[] pixels=new int[width*height];
        for(int y=0;y<height;y++) for(int x=0;x<width;x++) {
            int p=y*plane.getRowStride()+x*plane.getPixelStride();
            pixels[y*width+x]=android.graphics.Color.argb(rgba.get(p+3)&255,rgba.get(p)&255,rgba.get(p+1)&255,rgba.get(p+2)&255);
        }
        return Bitmap.createBitmap(pixels,width,height,Bitmap.Config.ARGB_8888);
    }
    void stopProducer() {
        if(!closed) {
            closed=true;
            try { if(renderer!=null) renderer.setSurface(null); }
            finally { reader.close(); }
        }
    }
    @Override public void close() {
        try { stopProducer(); }
        finally {
            surface.release();
            if(content!=null) content.discardDisplayList();
            if(renderer!=null) renderer.destroy();
        }
    }
}
