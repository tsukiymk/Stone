package com.trebledot.stone.runtime;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorSpace;
import android.hardware.HardwareBuffer;
import android.media.Image;
import android.media.ImageReader;
import android.view.Surface;

/** Image-owned GPU target, retained until its consumer finishes submitting the frame. */
final class ArtHardwareFrames implements AutoCloseable {
    final ImageReader reader;
    final Surface surface;
    private boolean closed;

    ArtHardwareFrames(int width,int height) {
        reader=ImageReader.newInstance(width,height,1,3,Boolean.getBoolean("stone.diagnostics")?0x303:0x300);
        surface=reader.getSurface();
    }
    Canvas begin() { return surface.lockHardwareCanvas(); }
    Image finish(Canvas canvas) {
        surface.unlockCanvasAndPost(canvas);
        for(int i=0;i<2000;i++) {
            Image image=reader.acquireLatestImage();
            if(image!=null) return image;
            try { Thread.sleep(1); }
            catch(InterruptedException error) { Thread.currentThread().interrupt();throw new IllegalStateException(error); }
        }
        throw new IllegalStateException("HWUI did not complete the GPU window frame");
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
    void stopProducer() { if(!closed) { closed=true;reader.close(); } }
    @Override public void close() { surface.release();stopProducer(); }
}
