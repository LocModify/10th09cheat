public class MainActivity extends Activity {
    static {
        System.loadLibrary("terraria_imgui");
    }

    public native void nativeOnTouch(int action, float x, float y);

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        int action = ev.getActionMasked();
        // Chỉ forward DOWN, MOVE, UP
        if (action == MotionEvent.ACTION_DOWN ||
            action == MotionEvent.ACTION_MOVE ||
            action == MotionEvent.ACTION_UP   ||
            action == MotionEvent.ACTION_CANCEL) {
            nativeOnTouch(action, ev.getX(), ev.getY());
        }
        return super.dispatchTouchEvent(ev);
    }
}
