package com.babycam;

import com.luka.carplay.cluster.ClusterLayerController;
import com.luka.carplay.core.AltScreenModule;
import com.luka.carplay.core.CarPlayApp;
import com.luka.carplay.framework.Log;
import com.luka.carplay.input.CursorPad;
import de.audi.app.terminalmode.dsi.carplay.DSICarplaySafe;
import de.audi.app.terminalmode.keyevents.Key;
import de.audi.app.terminalmode.keyevents.KeyState;
import de.audi.atip.base.IFrameworkAccess;
import de.audi.atip.hmi.HMIService;
import de.audi.atip.hmi.event.TouchEvent;
import de.audi.atip.hmi.view.IDisplayManager;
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
 *   side button (BABYCAM_KEY) press  show / hide on the centre screen
 *   side button twice                quick look on the driver display; again: ends it
 *                                    (one screen at a time: either ends the other)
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

    // Driver display. Contexts 83-85 are the mod's 80-82 plus our window (displayable 95).
    private static final int VC_FIRST = 80, VC_LAST = 82, VC_SHIFT = 3;
    static long doubleMs = 450L, pollMs = 400L, startMs = 8000L, answerGapMs = 1600L;
    private static boolean second, oneTap;        // a second press is down; a first press waits
    private static int tapSeq;
    private static int look;                      // 0 off, else the number of this quick look
    private static int lookSeq, switches;
    private static boolean lookLive, vcBad;
    private static long lookEnd, lookAnswer, vcSeen;

    private BabyCam() {}

    // ---- side button --------------------------------------------------------------------

    /** Side button down or up. @return true when it is ours. */
    private static boolean side(Key key, KeyState state) throws Exception {
        if (state.is(KeyState.PRESSED)) {
            if (pending) return true;             // a repeat of the same press
            sideDown = key.is(configuredKey()) && carPlayInFront();
            if (!sideDown) return false;
            pending = true;
            second = oneTap;                      // the first press waits no longer
            oneTap = false;
            tapSeq++;
            final int mine = ++seq;
            schedule(new TimerTask() { public void run() { held(mine); } }, HOLD_MS);
            return true;
        }
        if (!sideDown) return false;              // the up belongs to whoever got the down
        sideDown = false;
        if (pending) {
            pending = false;
            seq++;
            // Counted here, not on the timer thread: that one may be waiting for an answer.
            final boolean two = second;
            final int mine = ++tapSeq;
            second = false;
            oneTap = !two;
            schedule(new TimerTask() { public void run() { tapped(two, mine); } }, 0L);
        }
        return true;
    }

    /** Timer thread. */
    static void held(int mine) {
        try {
            synchronized (BabyCam.class) {
                if (!pending || seq != mine) return;
                pending = false;
                second = false;
            }
            endLook();
            if (ask("E") == '1') begin();
        } catch (Throwable t) { warn("hold", t); }
    }

    /** Timer thread. */
    static void tapped(boolean two, final int mine) {
        try {
            boolean now;
            synchronized (BabyCam.class) {
                now = editing || lookMs() == 0L;  // nothing to wait for
                if (now && tapSeq == mine) oneTap = false;
            }
            if (now) { endLook(); centre(); }
            else if (two) quickLook();
            else schedule(new TimerTask() { public void run() { single(mine); } }, doubleMs);
        } catch (Throwable t) { warn("tap", t); }
    }

    /** Timer thread: one press, and no second one came. */
    static void single(int mine) {
        try {
            synchronized (BabyCam.class) {
                if (!oneTap || tapSeq != mine) return;
                oneTap = false;
            }
            endLook();
            centre();
        } catch (Throwable t) { warn("press", t); }
    }

    private static void centre() throws Exception {
        ask("P");
        synchronized (BabyCam.class) { editing = false; }
    }

    // ---- quick look on the driver display -------------------------------------------------

    /** Timer thread: two presses. */
    private static void quickLook() {
        try {
            int now;
            synchronized (BabyCam.class) { now = look; }
            if (now != 0) { endLook(); return; }
            // The map of CarPlay is not up there: show it on the centre screen, never hide it.
            if (!vcUsable()) { send("1"); return; }
            synchronized (BabyCam.class) {
                look = ++lookSeq;
                lookLive = false;
                switches = 0;
                lookEnd = System.currentTimeMillis() + startMs;
                now = look;
            }
            poll(now);
        } catch (Throwable t) { warn("quick look", t); stopLook(); }
    }

    /** Timer thread, again and again while a quick look runs: the window needs it to stay. */
    static void poll(final int mine) {
        try {
            synchronized (BabyCam.class) { if (look != mine) return; }
            int a = ask("V " + layout());
            long t = System.currentTimeMillis();
            boolean end, never, first = false;
            synchronized (BabyCam.class) {
                if (look != mine) return;
                if (a == '1') {
                    if (!lookLive) { first = lookLive = true; lookEnd = t + lookMs(); }
                    lookAnswer = t;
                }
                never = !lookLive && (a == '0' || a == -1 || over(t));
                end = never || vcBad || over(t) || (lookLive && !fresh(t));
            }
            if (first) send("0");                 // it is up there now: leave the centre screen
            if (!end) { schedule(new TimerTask() { public void run() { poll(mine); } }, pollMs); return; }
            endLook();
            if (never || vcBad) send("1");        // show it on the centre screen instead
        } catch (Throwable t) { warn("quick look", t); stopLook(); }
    }

    private static void endLook() throws Exception {
        if (stopLook()) send("v");
    }
    private static synchronized boolean stopLook() {
        boolean was = look != 0;
        look = 0;
        lookLive = false;
        return was;
    }

    private static boolean over(long t) { return t >= lookEnd || lookEnd - t > 120000L; }
    private static boolean fresh(long t) { return t >= lookAnswer && t - lookAnswer < answerGapMs; }

    private static synchronized boolean vcUsable() {
        long d = System.currentTimeMillis() - vcSeen;
        return !vcBad && d >= 0L && d < 1500L;
    }

    /** s Sport, c Classic, f large map. */
    private static char layout() {
        if (!AltScreenModule.isSmallScreenViewArea()) return 'f';
        return "classic".equals(AltScreenModule.styleLabel()) ? 'c' : 's';
    }

    /**
     * In place of getCurrentContextID in AltScreenModule.switchLoop: runs on the one thread
     * that may switch the driver display, about every 250 ms while a CarPlay map is on it.
     * Puts our window over that map while a quick look has a live picture and takes it away
     * in every other case. The mod always sees its own context number.
     */
    public static int cluster(IDisplayManager d, int terminal) {
        int is = d.getCurrentContextID(terminal);
        try {
            int base = is > VC_LAST && is <= VC_LAST + VC_SHIFT ? is - VC_SHIFT : is;
            if (base < VC_FIRST || base > VC_LAST) return is;
            int want = base;
            synchronized (BabyCam.class) {
                long t = System.currentTimeMillis();
                vcSeen = t;
                if (is != base) switches = 0;     // the last one took
                if (look != 0 && lookLive && !vcBad && !over(t) && fresh(t)) want = base + VC_SHIFT;
                if (want != is && want != base && ++switches > 3) {      // it does not take
                    vcBad = true;
                    want = base;
                }
            }
            if (want != is) {
                d.switchContext(want, terminal, null);
                if (d.getCurrentContextID(terminal) == want) synchronized (BabyCam.class) { switches = 0; }
                ClusterLayerController.reapply();
                Log.i(TAG, "driver display " + is + " -> " + want);
            }
            return base;
        } catch (Throwable t) {
            vcBad = true;
            warn("driver display", t);
            return is;                            // a number of ours makes the mod put its own back
        }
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
        } catch (Throwable t) { warn("key", t); pending = sideDown = second = oneTap = false; return false; }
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

    /** NAME=value from babycam.env, "" when it is not there. */
    private static String setting(String key) throws Exception {
        File f = new File(configPath);
        String name = "";
        if (!f.canRead()) return name;
        BufferedReader r = new BufferedReader(new FileReader(f));
        try {
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                if (line.startsWith(key + "=")) name = line.substring(key.length() + 1).trim();
            }
        } finally {
            r.close();
        }
        return name;
    }

    /** BABYCAM_VC_SECONDS: how long a quick look lasts, 2 to 60. Anything else: 0, off. */
    static long lookMs() throws Exception {
        try {
            int n = Integer.parseInt(setting("BABYCAM_VC_SECONDS"));
            return n >= 2 && n <= 60 ? n * 1000L : 0L;
        } catch (NumberFormatException e) { return 0L; }
    }

    /** BABYCAM_KEY=right|left. No file, none or a typo: null, off. */
    static Key configuredKey() throws Exception {
        String name = setting("BABYCAM_KEY");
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
