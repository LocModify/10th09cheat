package com.terraria.mod;

import android.app.Activity;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.view.MotionEvent;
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

        // Bắt lỗi Java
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

        // Khởi tạo bắt lỗi Native (C++)
        File crashFile = new File(getExternalFilesDir(null), "crash.txt");
        initNativeCrashHandler(crashFile.getAbsolutePath());

        // Tạo môi trường OpenGL giả lập để test
        glView = new GLSurfaceView(this);
        glView.setEGLContextClientVersion(3); // Dùng OpenGL ES 3.0
        glView.setRenderer(new GLSurfaceView.Renderer() {
            @Override
            public void onSurfaceCreated(GL10 gl, EGLConfig config) {}
            @Override
            public void onSurfaceChanged(GL10 gl, int width, int height) {}
            @Override
            public void onDrawFrame(GL10 gl) {
                // Xoá màn hình bằng màu đen (giống game)
                android.opengl.GLES30.glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                android.opengl.GLES30.glClear(android.opengl.GLES30.GL_COLOR_BUFFER_BIT);
            }
        });
        setContentView(glView);

        // Gọi hook sau khi màn hình đã có OpenGL
        startHook();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (glView != null) glView.onResume();
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (glView != null) glView.onPause();
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        int action = ev.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE ||
            action == MotionEvent.ACTION_UP   || action == MotionEvent.ACTION_CANCEL) {
            nativeOnTouch(action, ev.getX(), ev.getY());
        }
        return super.dispatchTouchEvent(ev);
    }
}
