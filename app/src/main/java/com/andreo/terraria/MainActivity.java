package com.terraria.mod;

import android.app.Activity;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.view.MotionEvent;
import android.view.WindowManager; // Thêm import này
import java.io.File;
import java.io.FileWriter;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("terraria_imgui");
    }

    private GLSurfaceView glView;

    public native void startHook();
    public native void nativeOnTouch(int action, float x, float y);
    public native void initNativeCrashHandler(String path);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        // Ẩn thanh trạng thái để fix lệch cảm ứng
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);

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

        glView = new GLSurfaceView(this);
        glView.setEGLContextClientVersion(3);
        glView.setRenderer(new GLSurfaceView.Renderer() {
            @Override
            public void onSurfaceCreated(GL10 gl, EGLConfig config) {}
            @Override
            public void onSurfaceChanged(GL10 gl, int width, int height) {}
            @Override
            public void onDrawFrame(GL10 gl) {
                android.opengl.GLES30.glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                android.opengl.GLES30.glClear(android.opengl.GLES30.GL_COLOR_BUFFER_BIT);
            }
        });
        setContentView(glView);

        startHook();
    }

    @Override
    protected void onResume() { super.onResume(); if (glView != null) glView.onResume(); }
    @Override
    protected void onPause() { super.onPause(); if (glView != null) glView.onPause(); }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        int action = ev.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE ||
            action == MotionEvent.ACTION_UP   || action == MotionEvent.ACTION_CANCEL) {
            // Dùng getRawX/Y để lấy toạ độ tuyệt đối trên màn hình
            nativeOnTouch(action, ev.getRawX(), ev.getRawY());
        }
        return super.dispatchTouchEvent(ev);
    }
}
