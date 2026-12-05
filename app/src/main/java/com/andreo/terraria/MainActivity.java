package com.terraria.mod;

import android.app.Activity;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.view.MotionEvent;
import java.io.File;
import java.io.FileWriter;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("terraria_imgui");
    }

    public native void startHook();
    public native void nativeOnTouch(int action, float x, float y);
    public native void initNativeCrashHandler(String path); // Thêm hàm này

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

        startHook();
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
