package com.andreo.terraria;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import java.io.File;
import java.io.FileWriter;
import java.io.InputStream;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("terraria_imgui");
    }

    private GLSurfaceView glView;

    public native void startHook();
    // Tra ve true neu menu dang giu event (de game an touch khi cham vao menu)
    public native boolean nativeOnTouch(int action, float x, float y);
    public native void initNativeCrashHandler(String path);
    public native void loadFontFromAssets(byte[] fontData);
    public native void loadIconFromAssets(int w, int h, int[] pixels);
    public native void resetImgui();
    public native void pauseImgui();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY |
                View.SYSTEM_UI_FLAG_FULLSCREEN
        );

        Thread.setDefaultUncaughtExceptionHandler((thread, throwable) -> {
            try {
                File file = new File(getExternalFilesDir(null), "crash.txt");
                FileWriter writer = new FileWriter(file, true);
                writer.write("=== JAVA CRASH ===\n");
                writer.write(Log.getStackTraceString(throwable) + "\n\n");
                writer.close();
            } catch (Exception e) {}
            Process.killProcess(Process.myPid());
        });

        File crashFile = new File(getExternalFilesDir(null), "crash.txt");
        initNativeCrashHandler(crashFile.getAbsolutePath());

        try {
            InputStream is = getAssets().open("Roboto-Medium.ttf");
            byte[] buffer = new byte[is.available()];
            is.read(buffer);
            is.close();
            loadFontFromAssets(buffer);
        } catch (Exception e) {
            Log.e("TerrariaMod", "Loi doc font: " + e.getMessage());
        }

        try {
            InputStream is = getAssets().open("icon.png");
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inPreferredConfig = Bitmap.Config.ARGB_8888;
            options.inScaled = false;
            Bitmap bitmap = BitmapFactory.decodeStream(is, null, options);

            int width = bitmap.getWidth();
            int height = bitmap.getHeight();
            int[] pixels = new int[width * height];
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height);

            loadIconFromAssets(width, height, pixels);
            bitmap.recycle();
            is.close();
        } catch (Exception e) {
            Log.e("TerrariaMod", "Loi doc icon: " + e.getMessage());
        }

        glView = new GLSurfaceView(this);
        glView.setEGLContextClientVersion(3);
        // Giu EGL context khi pause: neu surface khong bi huy, GL objects (shader,
        // texture) con song -> resume khong phai dung lai gi ca. Neu surface bi
        // huy thi onSurfaceCreated -> resetImgui van dung lai backend an toan.
        glView.setPreserveEGLContextOnPause(true);
        glView.setRenderer(new GLSurfaceView.Renderer() {
            @Override
            public void onSurfaceCreated(GL10 gl, EGLConfig config) {
                resetImgui();
            }
            @Override
            public void onSurfaceChanged(GL10 gl, int width, int height) {}
            @Override
            public void onDrawFrame(GL10 gl) {
                android.opengl.GLES30.glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                android.opengl.GLES30.glClear(android.opengl.GLES30.GL_COLOR_BUFFER_BIT);
            }
        });

        glView.setOnTouchListener((v, event) -> {
            int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE ||
                action == MotionEvent.ACTION_UP   || action == MotionEvent.ACTION_CANCEL) {
                nativeOnTouch(action, event.getX(), event.getY());
            }
            return true;
        });

        setContentView(glView);
        startHook();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (glView != null) glView.onResume();
        startHook(); // Ep khoi tao lai hook khi resume (neu process bi khoi dong lai)
    }

    @Override
    protected void onPause() {
        super.onPause();
        pauseImgui();
        if (glView != null) glView.onPause();
    }
}
