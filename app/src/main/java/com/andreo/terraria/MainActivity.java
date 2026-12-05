package com.terraria.mod;

import android.app.Activity;
import android.os.Bundle;
import android.view.MotionEvent;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("terraria_imgui");
    }

    public native void startHook();
    public native void nativeOnTouch(int action, float x, float y);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        
        // Gọi hook sau khi Activity khởi tạo xong
        startHook();
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        int action = ev.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN ||
            action == MotionEvent.ACTION_MOVE ||
            action == MotionEvent.ACTION_UP   ||
            action == MotionEvent.ACTION_CANCEL) {
            nativeOnTouch(action, ev.getX(), ev.getY());
        }
        return super.dispatchTouchEvent(ev);
    }
}
