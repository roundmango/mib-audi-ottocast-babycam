package com.babycam;

import com.luka.carplay.core.CarPlayApp;
import com.luka.carplay.framework.Log;
import com.luka.carplay.input.CursorPad;
import de.audi.app.terminalmode.dsi.carplay.DSICarplaySafe;
import de.audi.app.terminalmode.keyevents.Key;
import de.audi.app.terminalmode.keyevents.KeyState;
import de.audi.atip.base.IFrameworkAccess;
import de.audi.atip.hmi.HMIService;
import de.audi.atip.hmi.event.TouchEvent;
import de.audi.atip.hmi.view.Screen;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.util.Timer;
import java.util.TimerTask;

/**
 * Console controls of the baby camera, only while the CarPlay screen is in front.
 *   side button (BABYCAM_KEY) press  show / hide
 *   side button hold                 move and resize: touchpad moves, knob resizes;
 *                                    knob press, BACK or the button finishes, as do 9 idle seconds
 * The buttons left and right of the knob do nothing in CarPlay by themselves.
 * Every hook returns false for "not ours" and never throws. Java 1.4.
 */
public final class BabyCam {
    private static final String TAG = "BabyCam";
    private static final int CARPLAY_SCREEN = 3200000;
    private static final int CARPLAY_CONTEXT = 78;
    static final long HOLD_MS = 600L;
    static long editMs = 9000L;
    static int answerMs = 300;
    static String configPath = "/mnt/app/root/hooks/babycam.env";
    static int port = 18556;

    private static Timer timer;
    private static DatagramSocket out;
    private static int seq;                       // guards the pending press
    private static boolean pending, sideDown;
    private static boolean editing, padOwned, haveLast, swallowKnob, swallowBack;
    private static long lastEdit;
    private static int lastX, lastY;
    private static double restX, restY, gain;

    private BabyCam() {}

    // ---- side button --------------------------------------------------------------------

    /** Side button down or up. @return true when it is ours. */
    private static boolean side(Key key, KeyState state) throws Exception {
        if (state.is(KeyState.PRESSED)) {
            if (pending) return true;             // a repeat of the same press
            sideDown = key.is(configuredKey()) && carPlayInFront();
            if (!sideDown) return false;
            pending = true;
            final int mine = ++seq;
            schedule(new TimerTask() { public void run() { held(mine); } }, HOLD_MS);
            return true;
        }
        if (!sideDown) return false;              // the up belongs to whoever got the down
        sideDown = false;
        if (pending) {
            pending = false;
            seq++;
            schedule(new TimerTask() { public void run() { tapped(); } }, 0L);
        }
        return true;
    }

    /** Timer thread. */
    static void held(int mine) {
        try {
            synchronized (BabyCam.class) {
                if (!pending || seq != mine) return;
                pending = false;
            }
            if (ask("E") == '1') begin();
        } catch (Throwable t) { warn("hold", t); }
    }

    /** Timer thread. */
    static void tapped() {
        try {
            ask("P");
            synchronized (BabyCam.class) { editing = false; }
        } catch (Throwable t) { warn("tap", t); }
    }

    // ---- moving and resizing ------------------------------------------------------------

    private static synchronized void begin() {
        editing = true;
        haveLast = false;
        restX = restY = 0.0;
        lastEdit = System.currentTimeMillis();
        gain = 0.8;
        try {
            gain = 820.0 / CursorPad.touchpadResolutionForType(CursorPad.snapshotKeyboardType(CarPlayApp.framework()));
        } catch (Throwable t) { warn("touchpad size", t); }
    }

    private static boolean editing() {
        if (editing) {
            long idle = System.currentTimeMillis() - lastEdit;
            if (idle < 0L || idle > editMs) finish();
        }
        return editing;
    }

    private static void finish() {
        editing = false;
        try { send("e"); } catch (Throwable t) { warn("finish", t); }
    }

    /** Start of CursorPad.touchPad*. phase 0 down, 1 move, 2 up. @return true when consumed. */
    public static synchronized boolean pad(int terminal, TouchEvent e, int phase) {
        try {
            if (terminal != 0 || e == null) return false;
            boolean on = editing();
            if (!on && !padOwned) return false;
            if (phase == 2) {                     // the up belongs to whoever got the down
                boolean ours = padOwned;
                padOwned = haveLast = false;
                return ours;
            }
            if (!on) {
                if (phase == 1) return true;      // rest of a slide that began while moving
                padOwned = false;
                return false;
            }
            if (!carPlayInFront()) { finish(); padOwned = false; return false; }
            int id = e.getID();
            if (phase == 0) {
                if (id == TouchEvent.TOUCH_PAD_PRESSED) { padOwned = true; haveLast = false; }
                return true;
            }
            if (id != TouchEvent.TOUCH_PAD_MOVED_ABS) return true;
            if (e.isPalm() || e.getFingerCount() != 1) { haveLast = false; return true; }
            int x = e.getX(), y = e.getY();
            if (haveLast) {
                restX += (x - lastX) * gain;
                restY += (y - lastY) * gain;
                int dx = (int) restX, dy = (int) restY;
                if (dx != 0 || dy != 0) {
                    restX -= dx; restY -= dy;
                    lastEdit = System.currentTimeMillis();
                    send("M " + dx + " " + dy);
                }
            }
            haveLast = true; lastX = x; lastY = y;
            return true;
        } catch (Throwable t) {
            warn("touchpad", t);
            editing = padOwned = false;
            return false;
        }
    }

    /** Start of updateRotary. */
    public static synchronized boolean rotary(int steps) {
        try {
            if (!editing()) return false;
            if (steps != 0) { lastEdit = System.currentTimeMillis(); send("Z " + steps); }
            return true;
        } catch (Throwable t) { warn("knob", t); editing = false; return false; }
    }

    /** In place of CursorPad.knobKey. */
    public static boolean knobKey(DSICarplaySafe d, boolean pressed) {
        synchronized (BabyCam.class) {
            if (pressed) {
                swallowKnob = editing();
                if (swallowKnob) { finish(); return true; }
            } else if (swallowKnob) { swallowKnob = false; return true; }
        }
        return CursorPad.knobKey(d, pressed);
    }

    /** Start of updateKey: the side button, and BACK only to finish. */
    public static synchronized boolean key(Key key, KeyState state) {
        try {
            if (key.isOneOf(Key.SOFTKEY_EAST, Key.SOFTKEY_WEST)) return side(key, state);
            if ((!editing && !swallowBack) || !Key.BACK.is(key)) return false;
            if (state.is(KeyState.PRESSED)) {
                swallowBack = editing();
                if (swallowBack) finish();
                return swallowBack;
            }
            boolean ours = swallowBack;
            swallowBack = false;
            return ours;
        } catch (Throwable t) { warn("key", t); pending = sideDown = false; return false; }
    }

    // ---- helpers ------------------------------------------------------------------------

    private static boolean carPlayInFront() {
        if (!CarPlayApp.isActive()) return false;
        IFrameworkAccess fw = CarPlayApp.framework();
        HMIService hmi = fw == null ? null : fw.getHMIService();
        if (hmi == null) return false;
        Screen s = hmi.getRootWindow(0).getCurrentScreen();
        return s != null && s.getID() == CARPLAY_SCREEN
            && hmi.getDisplayManager().getCurrentContextID(0) == CARPLAY_CONTEXT;
    }

    /** BABYCAM_KEY=right|left from babycam.env. No file, none or a typo: null, off. */
    static Key configuredKey() throws Exception {
        File f = new File(configPath);
        if (!f.canRead()) return null;
        String name = "";
        BufferedReader r = new BufferedReader(new FileReader(f));
        try {
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                if (line.startsWith("BABYCAM_KEY=")) name = line.substring(12).trim();
            }
        } finally {
            r.close();
        }
        if (name.equalsIgnoreCase("right")) return Key.SOFTKEY_EAST;
        return name.equalsIgnoreCase("left") ? Key.SOFTKEY_WEST : null;
    }

    private static void schedule(TimerTask t, long ms) {
        if (timer == null) timer = new Timer(true);
        try {
            timer.schedule(t, ms);
        } catch (IllegalStateException e) {
            timer = new Timer(true);
            timer.schedule(t, ms);
        }
    }

    private static DatagramPacket packet(String m) throws Exception {
        byte[] b = m.getBytes("ISO-8859-1");
        return new DatagramPacket(b, b.length, InetAddress.getByAddress(new byte[] { 127, 0, 0, 1 }), port);
    }

    /** Loopback datagram; does not wait for, or need, a receiver. */
    private static void send(String m) throws Exception {
        if (out == null) out = new DatagramSocket();
        out.send(packet(m));
    }

    /** Timer thread only. The one-byte answer, or -1 when camera_overlay is not there. */
    private static int ask(String m) throws Exception {
        DatagramSocket s = new DatagramSocket();
        try {
            s.setSoTimeout(answerMs);
            s.send(packet(m));
            DatagramPacket r = new DatagramPacket(new byte[4], 4);
            try { s.receive(r); } catch (java.io.IOException none) { return -1; }
            return r.getLength() == 1 ? r.getData()[0] : -1;
        } finally {
            s.close();
        }
    }

    private static void warn(String what, Throwable t) {
        try { Log.w(TAG, what + " ignored: " + t); } catch (Throwable ignored) { }
    }
}
