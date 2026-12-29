package com.babycam;

import java.io.*;
import java.lang.reflect.*;
import java.net.*;
import java.lang.reflect.Proxy;
import java.util.*;
import java.util.zip.*;
import org.objectweb.asm.*;
import org.objectweb.asm.tree.*;

/** Runs the patched stock state machine against fakes. Args: installed.jar patched.jar */
public final class HookTest {
    static sun.misc.Unsafe unsafe;
    static volatile int screen, context;
    static boolean hmiBroken;

    static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
        System.out.println("ok   " + what);
    }

    static Field field(Class<?> c, String n) throws Exception {
        for (; c != null; c = c.getSuperclass())
            try { Field f = c.getDeclaredField(n); f.setAccessible(true); return f; } catch (NoSuchFieldException e) { }
        throw new NoSuchFieldException(n);
    }

    /** Interface fake: answers the few calls we care about, zero/null/fakes for the rest. */
    static Object fake(final Class<?> type) {
        return Proxy.newProxyInstance(HookTest.class.getClassLoader(), new Class<?>[] { type }, new InvocationHandler() {
            public Object invoke(Object p, Method m, Object[] a) {
                if (m.getName().equals("getHMIService") && hmiBroken) throw new IllegalStateException("broken HMI");
                if (m.getName().equals("getID")) return screen;
                if (m.getName().equals("getCurrentContextID")) return context;
                Class<?> r = m.getReturnType();
                if (r == boolean.class) return false;
                if (r == int.class) return 0;
                if (r == long.class) return 0L;
                return r.isInterface() ? fake(r) : null;
            }
        });
    }
    static Object make(String n) throws Exception { return unsafe.allocateInstance(Class.forName(n)); }

    static final String R = "SOFTKEY_EAST", L = "SOFTKEY_WEST";
    /** Side button down for ms, then wait. "messages|down up": y = ours, n = went on to CarPlay. */
    static String press(String k, long ms) throws Exception {
        got.setLength(0);
        boolean d = hard(k, "PRESSED"); Thread.sleep(ms); boolean u = hard(k, "RELEASED"); Thread.sleep(500);
        return messages() + "|" + (d ? "y" : "n") + (u ? "y" : "n");
    }
    /** Two quick presses. "y" for each half that was ours. */
    static String twice() throws Exception {
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < 2; i++) { if (i > 0) Thread.sleep(100); s.append(hard(R, "PRESSED") ? "y" : "n"); Thread.sleep(40); s.append(hard(R, "RELEASED") ? "y" : "n"); }
        Thread.sleep(50);
        return s.toString();
    }
    static final StringBuffer got = new StringBuffer();
    static volatile char answer = '1';              // 0: camera_overlay does not answer
    static volatile char vcAnswer = '1';

    // ---- driver display: the mod's own switching thread against a fake display ----
    static volatile int cluster = 74;               // what the driver display shows
    static volatile boolean clusterRefuses, clusterBreaks;
    static final StringBuffer path = new StringBuffer();
    static Object display() {
        final Class<?> t = de.audi.atip.hmi.view.IDisplayManager.class;
        return Proxy.newProxyInstance(HookTest.class.getClassLoader(), new Class<?>[] { t }, new InvocationHandler() {
            public Object invoke(Object p, Method m, Object[] a) {
                if (m.getName().equals("getCurrentContextID")) return cluster;
                if (m.getName().equals("switchContext")) {
                    int to = (Integer) a[0];
                    path.append(to).append(' ');
                    if (to > 82 && clusterBreaks) throw new IllegalStateException("display");
                    if (!(to > 82 && clusterRefuses)) cluster = to;
                }
                Class<?> r = m.getReturnType();
                return r == boolean.class ? (Object) false : r == int.class ? (Object) 0 : null;
            }
        });
    }
    static void want(int ctx) throws Exception {
        Class<?> c = com.luka.carplay.core.AltScreenModule.class;
        Object lock = field(c, "LOCK").get(null);
        synchronized (lock) { field(c, "desiredCtx").setInt(null, ctx); lock.notifyAll(); }
    }
    static boolean until(int ctx, long ms) throws Exception {
        for (long end = System.currentTimeMillis() + ms; System.currentTimeMillis() < end; Thread.sleep(10)) if (cluster == ctx) return true;
        return false;
    }
    static void driverDisplay(File env) throws Exception {
        Class<?> c = com.luka.carplay.core.AltScreenModule.class;
        config(env, "BABYCAM_KEY=right\nBABYCAM_VC_SECONDS=2\n");
        String r = press(R, 100); check(r.equals("P|yy"), "one press: centre screen " + r);
        r = twice() + messages(); check(r.equals("yyyy1"), "no CarPlay map up there: two presses show it on the centre screen, never hide it " + r);
        final Object alt = unsafe.allocateInstance(c);
        field(c, "dm").set(alt, display()); field(c, "rendererReady").setBoolean(null, true);
        field(c, "currentCtx").setInt(null, -1); field(c, "desiredCtx").setInt(null, 81);
        final Method loop = c.getDeclaredMethod("switchLoop"); loop.setAccessible(true);
        Thread w = new Thread() { public void run() { try { loop.invoke(alt); } catch (Exception e) { e.printStackTrace(); } } };
        w.setDaemon(true); w.start();
        check(until(81, 2000) && path.toString().equals("72 81 "), "the mod reaches its own map as always: " + path);
        Thread.sleep(700); path.setLength(0); got.setLength(0); Thread.sleep(800);
        check(path.length() == 0 && messages().equals(""), "nothing happens up there without a press");

        r = press(R, 60); check(r.equals("P|yy") && path.length() == 0, "one press never touches the driver display " + r); got.setLength(0);
        twice(); check(until(84, 1500), "two presses: camera over the map"); check(path.toString().equals("84 "), "straight there: " + path);
        want(80); check(until(83, 1500), "a turn comes up: arrows and camera " + path);
        want(82); check(until(85, 1500), "the car's own map: also"); want(81); Thread.sleep(2800); check(cluster == 81, "and back to the map alone"); got.setLength(0);
        long t0 = System.currentTimeMillis(); twice(); check(until(84, 1500) && until(81, 3500) && System.currentTimeMillis() - t0 > 2000, "ends by itself " + path + " bad=" + field(BabyCam.class, "vcBad").get(null)); Thread.sleep(500);
        check(cluster == 81 && messages().matches("V f 0 (V f )+v"), "repeated while on, then told to stop");
        path.setLength(0); twice(); until(84, 1500); twice(); check(until(81, 900), "two presses again ends it sooner " + path); Thread.sleep(400);
        got.setLength(0); twice(); check(until(84, 1500), "two presses once more"); Thread.sleep(900); r = messages();
        check(r.matches("V f 0( V f)*"), "it leaves the centre screen once it is up there, and nothing toggles that " + r);
        press(R, 60); check(until(81, 400), "one press during a look ends it"); Thread.sleep(600); path.setLength(0);
        twice(); until(84, 1500); got.setLength(0); hard(R, "PRESSED"); hard(R, "RELEASED"); Thread.sleep(700); r = messages();
        check(r.matches("(V f )*v P") && cluster == 81, "and shows it on the centre screen " + r); path.setLength(0);
        got.setLength(0); hard(R, "PRESSED"); hard(R, "RELEASED"); Thread.sleep(650); hard(R, "PRESSED"); hard(R, "RELEASED"); Thread.sleep(600); r = messages();
        check(r.equals("P P") && path.length() == 0, "two slow presses: shown, then hidden, centre screen only " + r);
        hard(R, "PRESSED"); hard(R, "RELEASED"); Thread.sleep(60); r = press(R, 900); check(r.equals("E|yy") && path.length() == 0, "press then hold: only move/resize " + r);
        r = press(R, 60); check(r.equals("P|yy") && path.length() == 0, "press while moving finishes at once " + r); messages();

        twice(); until(84, 1500); vcAnswer = '2'; check(until(81, 2300), "video stops: the map comes back"); vcAnswer = 0; Thread.sleep(600);
        path.setLength(0); got.setLength(0); twice(); Thread.sleep(700); r = messages(); check(path.length() == 0, "camera program gone: display never touched " + r);
        vcAnswer = '0'; got.setLength(0); twice(); Thread.sleep(500); hard("BACK", "PRESSED"); r = messages();
        check(path.length() == 0, "no camera: display never touched " + r);
        vcAnswer = '2'; got.setLength(0); twice(); Thread.sleep(900); check(path.length() == 0, "video still starting: waits"); vcAnswer = '1'; check(until(84, 1500), "then shows"); until(81, 4000); Thread.sleep(500);

        twice(); until(84, 1500); want(74); check(until(74, 1500), "CarPlay ends during a look: the car's own display"); Thread.sleep(2600); check(cluster == 74, "and stays");
        want(81); until(81, 2000); Thread.sleep(800);
        answer = 0; press(R, 60); path.setLength(0); r = twice(); check(r.equals("yyyy") && until(84, 1500), "camera program slow to answer: two presses still count as two"); answer = '1'; until(81, 4000); Thread.sleep(500);
        config(env, "BABYCAM_KEY=right\nBABYCAM_VC_SECONDS=0\n"); path.setLength(0); r = press(R, 60); check(r.equals("P|yy") && path.length() == 0, "0 seconds: off, press as before " + r);
        config(env, "BABYCAM_KEY=right\nBABYCAM_VC_SECONDS=2\n");
        clusterRefuses = true; path.setLength(0); twice(); Thread.sleep(2000); String p = path.toString(); Thread.sleep(600);
        check(cluster == 81 && p.equals("84 84 84 ") && path.toString().equals(p), "the car refuses: three tries, then never again " + path);
        messages(); twice(); r = messages(); check(r.equals("1"), "then two presses show it on the centre screen " + r); clusterRefuses = false;
        field(BabyCam.class, "vcBad").setBoolean(null, false); clusterBreaks = true; path.setLength(0); twice(); Thread.sleep(1800);
        check(cluster == 81 && path.toString().equals("84 "), "switching throws: map stays, not tried again " + path); clusterBreaks = false;
        field(BabyCam.class, "vcBad").setBoolean(null, false);
        Method lay = BabyCam.class.getDeclaredMethod("layout"); lay.setAccessible(true); String seen = "";
        Class<?> st = Class.forName("com.luka.carplay.core.AltscreenControlServer");
        for (int size = 0; size < 2; size++) for (String n : new String[] { "STYLE_SPORT", "STYLE_CLASSIC", "STYLE_UNKNOWN" }) {
            field(c, "desiredViewAreaMode").setInt(null, size); field(c, "clusterStyle").setInt(null, field(st, n).getInt(null));
            seen += lay.invoke(null);
        }
        check(seen.equals("fffscs"), "large map, Sport and Classic are told apart: " + seen);
        cluster = 84; check(until(81, 1000), "left over camera display is taken away");
        cluster = 72; check(until(81, 1500), "the mod's own repair still works");
        config(env, "BABYCAM_KEY=right\n");
        check(w.isAlive(), "the mod's thread is alive");
    }

    static void contexts() throws Exception {
        Class<?> c = Class.forName("de.audi.tghu.fwhmi.DisplayManagerMIB2High");
        Object d = unsafe.allocateInstance(c);
        field(c, "framework").set(d, fake(de.audi.atip.base.IFrameworkAccess.class));
        Method m = c.getDeclaredMethod("defineContexts"); m.setAccessible(true); m.invoke(d);
        Object[] dc = (Object[]) field(c, "dc").get(d);
        String[] w = { "[98, 101, 102, 99]", "[99]", "[98, 101, 102, 33]", "[98, 101, 102, 95, 99]", "[95, 99]", "[98, 101, 102, 95, 33]" };
        StringBuilder s = new StringBuilder();
        for (int i = 0; i < 6; i++) {
            String have = Arrays.toString((int[]) dc[80 + i].getClass().getMethod("getDisplayableList").invoke(dc[80 + i]));
            if (!have.equals(w[i])) throw new AssertionError("context " + (80 + i) + " is " + have);
        }
        check(dc.length == 86, "driver display contexts 80-82 unchanged, 83-85 are the same with the camera");
        for (int i = 0; i < 83; i++) if (dc[i] != null) for (int x : (int[]) dc[i].getClass().getMethod("getDisplayableList").invoke(dc[i]))
            if (x == 95) throw new AssertionError("95 in " + i);
        check(true, "no other context has the driver display window");
    }

    static String messages() throws Exception { Thread.sleep(80); String s = got.toString().trim(); got.setLength(0); return s; }

    static Object touch(int id, int x, int y, int fingers, boolean palm) throws Exception {
        Object e = make("de.audi.atip.hmi.event.TouchEvent");
        for (Class<?> c = e.getClass(); c != null; c = c.getSuperclass()) for (Field f : c.getDeclaredFields()) {
            if (Modifier.isStatic(f.getModifiers())) continue;
            f.setAccessible(true); String n = f.getName().toLowerCase();
            if (f.getType() == int.class) f.setInt(e, n.contains("finger") ? fingers : n.equals("x") ? x : n.equals("y") ? y : (n.equals("id") || n.contains("eventid")) ? id : 0);
            else if (f.getType() == boolean.class && n.contains("palm")) f.setBoolean(e, palm);
        }
        de.audi.atip.hmi.event.TouchEvent t = (de.audi.atip.hmi.event.TouchEvent) e;
        if (t.getID() != id || t.getX() != x || t.getY() != y || t.getFingerCount() != fingers || t.isPalm() != palm) throw new AssertionError("touch fake");
        return e;
    }
    /** true when the touch was consumed; the car's own path hits the null model instead. */
    static boolean pad(int phase, int id, int x, int y, int fingers, boolean palm) throws Exception {
        Object e = touch(id, x, y, fingers, palm);
        for (Method m : Class.forName("com.luka.carplay.input.CursorPad").getMethods()) {
            if (!m.getName().equals(new String[] { "touchPadPressed", "touchPadPositionMoved", "touchPadReleased" }[phase])) continue;
            try { if (phase == 1) m.invoke(null, null, 0, 0, x, y, 0, e); else m.invoke(null, null, x, y, 0, e); return true; }
            catch (InvocationTargetException t) { if (t.getCause() instanceof NullPointerException) return false; throw t; }
        }
        throw new AssertionError();
    }
    static boolean down(int x, int y) throws Exception { return pad(0, 10904, x, y, 1, false); }
    static boolean move(int x, int y) throws Exception { return pad(1, 10911, x, y, 1, false); }
    static boolean up() throws Exception { return pad(2, 10905, 0, 0, 0, false); }

    static Object keys;
    /** Patched CarPlay key controller; without its outer object the car's own path fails with an NPE. */
    static boolean consumed(String m, Class<?>[] t, Object... a) throws Exception {
        Method k = keys.getClass().getMethod(m, t); k.setAccessible(true);
        try { k.invoke(keys, a); return true; } catch (InvocationTargetException e) { if (e.getCause() instanceof NullPointerException) return false; throw e; }
    }
    static boolean turn(int n) throws Exception { return consumed("updateRotary", new Class<?>[] { int.class }, n); }
    static boolean hard(String name, String state) throws Exception {
        String p = "de.audi.app.terminalmode.keyevents."; Class<?> k = Class.forName(p + "Key"), s = Class.forName(p + "KeyState");
        return consumed("updateKey", new Class<?>[] { k, s }, field(k, name).get(null), field(s, state).get(null));
    }

    static void config(File f, String s) throws Exception { FileWriter w = new FileWriter(f); w.write(s); w.close(); }

    public static void main(String[] a) throws Exception {
        unsafe = (sun.misc.Unsafe) field(sun.misc.Unsafe.class, "theUnsafe").get(null);
        DatagramSocket box = new DatagramSocket(0, InetAddress.getByAddress(new byte[] { 127, 0, 0, 1 }));
        
        BabyCam.port = box.getLocalPort();
        final DatagramSocket fbox = box;
        Thread rx = new Thread() { public void run() { try { for (;;) {
            DatagramPacket p = new DatagramPacket(new byte[64], 64); fbox.receive(p);
            String m = new String(p.getData(), 0, p.getLength()); got.append(m).append(' ');
            if (m.startsWith("V ") && vcAnswer != 0) fbox.send(new DatagramPacket(new byte[] { (byte) vcAnswer }, 1, p.getSocketAddress()));
            if ((m.equals("P") || m.equals("E")) && answer != 0) fbox.send(new DatagramPacket(new byte[] { (byte) answer }, 1, p.getSocketAddress()));
        } } catch (Exception e) { e.printStackTrace(); } } };
        rx.setDaemon(true); rx.start();
        File env = File.createTempFile("babycam", ".env");
        BabyCam.configPath = env.getPath();
        field(Class.forName("de.esolutions.hmi.widgets.audi.base.AbstractWidget"), "framework")
            .set(null, fake(de.audi.atip.base.IFrameworkAccess.class));     // stock classes fetch log channels from it
        Class<?> app = com.luka.carplay.core.CarPlayApp.class;
        Object ref = unsafe.allocateInstance(com.luka.carplay.core.FrameworkRef.class);
        field(ref.getClass(), "fw").set(ref, fake(de.audi.atip.base.IFrameworkAccess.class));
        field(app, "fwRef").set(null, ref);
        Field active = field(app, "active");

        keys = make("de.audi.app.terminalmode.dsi.carplay.CarplayDSILifecycleController$TerminalModeDSIKeyEventsController");
        field(keys.getClass(), "this$0").set(keys, make("de.audi.app.terminalmode.dsi.carplay.CarplayDSILifecycleController"));
        active.setBoolean(null, true); screen = 3200000; context = 78;
        config(env, "# comment\nBABYCAM_KEY=right\n");
        String r = press(R, 100); check(r.equals("P|yy"), "right button press: one show/hide " + r);
        r = press(L, 100); check(r.equals("|nn"), "left button untouched " + r);
        check(!hard("SOFTKEY_SOUTHEAST", "PRESSED") && !hard("SOFTKEY_NORTHEAST", "PRESSED") && !hard("JS_EAST", "PRESSED"), "other keys untouched");
        check(!turn(1) && !down(1, 1) && !hard("BACK", "PRESSED") && !hard("DDS_SELECT", "PRESSED") && messages().equals(""), "knob, touchpad and BACK are CarPlay's when not moving");
        got.setLength(0); hard(R, "PRESSED"); hard(R, "PRESSED"); hard(R, "RELEASED"); hard(R, "RELEASED"); Thread.sleep(300);
        check(messages().equals("P"), "doubled events count once");
        got.setLength(0); hard(R, "PRESSED"); Thread.sleep(900); r = press(R, 100); check(r.equals("P|yy"), "a lost release does not block the next press " + r);
        answer = '0'; r = press(R, 900); check(r.equals("E|yy") && !turn(1), "no camera picture: hold changes nothing " + r);
        answer = 0; r = press(R, 900) + press(R, 100); check(r.equals("E|yyP|yy") && !turn(1), "camera program not running: nothing happens " + r); answer = '1';
        screen = 1234; r = press(R, 100); check(r.equals("|nn"), "outside CarPlay: stock " + r); screen = 3200000;
        context = 80; r = press(R, 100); check(r.equals("|nn"), "other display context: stock " + r); context = 78;
        active.setBoolean(null, false); r = press(R, 100); check(r.equals("|nn"), "CarPlay not active: stock " + r); active.setBoolean(null, true);
        hmiBroken = true; r = press(R, 100); check(r.equals("|nn"), "HMI call throws: stock, nothing escapes " + r); hmiBroken = false;

        r = press(R, 900); check(r.equals("E|yy"), "right button hold: move/resize starts " + r);
        check(down(100, 100) && move(100, 100) && move(110, 90) && up(), "slides are ours"); r = messages();
        check(r.matches("M \\d+ -\\d+"), "finger right and up moves the tile right and up: " + r);
        check(turn(2) && turn(-1) && messages().equals("Z 2 Z -1"), "knob resizes");
        down(0, 0); move(0, 0); pad(1, 10911, 200, 200, 2, false); move(210, 210); move(210, 210); up();
        check(messages().equals(""), "two fingers or a lifted finger never make it jump");
        down(0, 0); check(hard("DDS_SELECT", "PRESSED") && hard("DDS_SELECT", "RELEASED") && messages().equals("e"), "knob press finishes, CarPlay gets no click");
        check(move(50, 50) && up() && messages().equals("") && !down(1, 1) && !turn(1), "rest of that slide is dropped, then CarPlay has the controls back");
        press(R, 900); check(hard("BACK", "PRESSED") && hard("BACK", "RELEASED") && messages().equals("e") && !hard("BACK", "PRESSED"), "BACK finishes once");
        press(R, 900); r = press(R, 100); check(r.equals("P|yy") && !turn(1), "right button press finishes " + r);
        press(R, 900); screen = 1234; check(!down(1, 1) && !turn(1) && messages().equals("e"), "leaving CarPlay finishes"); screen = 3200000;
        BabyCam.editMs = 300; press(R, 900); check(!turn(1) && messages().equals("e"), "ends by itself when idle"); BabyCam.editMs = 9000;

        driverDisplay(env); contexts();

        config(env, "BABYCAM_KEY=left\n"); r = press(L, 100) + press(R, 100); check(r.equals("P|yy|nn"), "button is configurable " + r);
        for (String bad : new String[] { "none", "", "back", "radio" }) { config(env, "BABYCAM_KEY=" + bad + "\n"); r = press(R, 10); check(r.equals("|nn"), "BABYCAM_KEY=" + bad + ": off"); }
        env.delete(); r = press(R, 10); check(r.equals("|nn"), "no babycam.env: stock");

        // Jar contents: only the two planned classes changed or were added, plus ours.
        ZipFile in = new ZipFile(a[0]), out = new ZipFile(a[1]);
        List<String> diff = new ArrayList<String>();
        for (Enumeration<? extends ZipEntry> e = out.entries(); e.hasMoreElements(); ) {
            ZipEntry o = e.nextElement(), i = in.getEntry(o.getName());
            if (i == null || i.getCrc() != o.getCrc() || i.getSize() != o.getSize()) diff.add((i == null ? "+" : "~") + o.getName());
        }
        Collections.sort(diff);
        List<String> not = new ArrayList<String>();
        int ours = 0;
        for (String d : diff) if (d.matches("\\+com/babycam/BabyCam(\\$\\d+)?\\.class")) ours++; else not.add(d);
        check(not.toString().equals("[~com/luka/carplay/core/AltScreenModule.class, ~com/luka/carplay/input/CursorPad.class, "
            + "~de/audi/app/terminalmode/dsi/carplay/CarplayDSILifecycleController$TerminalModeDSIKeyEventsController.class, "
            + "~de/audi/tghu/fwhmi/DisplayManagerMIB2High.class]") && out.size() == in.size() + ours, "jar differs only in " + diff);
        for (String d : diff) {
            ClassNode c = new ClassNode();
            new ClassReader(out.getInputStream(out.getEntry(d.substring(1)))).accept(c, 0);
            check(c.version == 48, d.substring(1) + " is Java 1.4 bytecode");
            if (d.contains("DisplayManager")) check(arrays(c).contains("[16, 97, 96, 59]") && !arrays(c).contains("[16, 97, 59]"),
                "context 78 is {16, 97, 96, 59}");
        }
        Class.forName("de.audi.tghu.fwhmi.DisplayManagerMIB2High", false, HookTest.class.getClassLoader()).getDeclaredMethods();
    }

    static String arrays(ClassNode c) throws Exception {
        StringBuilder s = new StringBuilder();
        for (MethodNode m : c.methods) {
            List<Integer> cur = null; int last = -1;
            for (AbstractInsnNode i = m.instructions.getFirst(); i != null; i = i.getNext()) {
                int op = i.getOpcode();
                if (op == Opcodes.NEWARRAY) cur = new ArrayList<Integer>();
                else if (op == Opcodes.BIPUSH) last = ((IntInsnNode) i).operand;
                else if (op == Opcodes.IASTORE && cur != null) cur.add(last);
                else if (op != Opcodes.DUP && op >= 0 && !(op >= Opcodes.ICONST_0 && op <= Opcodes.ICONST_5) && cur != null) { s.append(cur); cur = null; }
            }
        }
        return s.toString();
    }
}
