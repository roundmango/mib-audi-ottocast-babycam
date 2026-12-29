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
    static final StringBuffer got = new StringBuffer();
    static volatile char answer = '1';              // 0: camera_overlay does not answer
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
        check(diff.toString().equals("[+com/babycam/BabyCam$1.class, +com/babycam/BabyCam$2.class, +com/babycam/BabyCam.class, "
            + "~com/luka/carplay/input/CursorPad.class, "
            + "~de/audi/app/terminalmode/dsi/carplay/CarplayDSILifecycleController$TerminalModeDSIKeyEventsController.class, "
            + "~de/audi/tghu/fwhmi/DisplayManagerMIB2High.class]") && out.size() == in.size() + 3, "jar differs only in " + diff);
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
