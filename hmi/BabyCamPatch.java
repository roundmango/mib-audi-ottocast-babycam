import java.io.*;
import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;
import java.util.zip.*;
import org.objectweb.asm.*;
import org.objectweb.asm.tree.*;

/**
 * installed carplay_hook.jar + stock lsd.jar -> carplay_hook.jar with the camera.
 * Every other entry is copied byte for byte. Refuses inputs it does not know.
 * Args: installed.jar stock_lsd.jar(unused) compiledClassesDir out.jar
 */
public final class BabyCamPatch {
    static final String JAR_SHA = "ffd2381a940ac72e12b5dd576ff1da247a9c80a914fef89d88b9f78cd58fed0d";
    static final String DM = "de/audi/tghu/fwhmi/DisplayManagerMIB2High.class";
    static final String DM_SHA = "2bd838105cfbf32d976201a0fda8fb48bc83bc9917f38ee2cb91824b33c62322";
    static final String PAD = "com/luka/carplay/input/CursorPad.class";
    static final String KEYS = "de/audi/app/terminalmode/dsi/carplay/CarplayDSILifecycleController$TerminalModeDSIKeyEventsController.class";
    static final String CAM = "com/babycam/BabyCam";

    static void need(boolean ok, String msg) { if (!ok) throw new IllegalStateException(msg); }

    static String sha(byte[] b) throws Exception {
        StringBuilder s = new StringBuilder();
        for (byte x : MessageDigest.getInstance("SHA-256").digest(b)) s.append(String.format("%02x", x));
        return s.toString();
    }

    static byte[] all(InputStream in) throws IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] b = new byte[8192];
        for (int n; (n = in.read(b)) > 0; ) o.write(b, 0, n);
        return o.toByteArray();
    }

    /** Main context 78: {16, 97, 59} -> {16, 97, 96, 59}; index 0 is the front. */
    static byte[] displayManager(byte[] in) throws Exception {
        need(sha(in).equals(DM_SHA), "unknown DisplayManagerMIB2High " + sha(in));
        ClassNode c = new ClassNode();
        new ClassReader(in).accept(c, 0);
        int edits = 0;
        for (MethodNode m : c.methods) {
            List<AbstractInsnNode> code = new ArrayList<AbstractInsnNode>();
            for (AbstractInsnNode i = m.instructions.getFirst(); i != null; i = i.getNext())
                if (i.getOpcode() >= 0) code.add(i);
            int[] ops = { Opcodes.ICONST_3, Opcodes.NEWARRAY, Opcodes.DUP, Opcodes.ICONST_0, Opcodes.BIPUSH, Opcodes.IASTORE,
                Opcodes.DUP, Opcodes.ICONST_1, Opcodes.BIPUSH, Opcodes.IASTORE,
                Opcodes.DUP, Opcodes.ICONST_2, Opcodes.BIPUSH, Opcodes.IASTORE };
            search:
            for (int at = 0; at + ops.length <= code.size(); at++) {
                for (int k = 0; k < ops.length; k++) if (code.get(at + k).getOpcode() != ops[k]) continue search;
                if (arg(code.get(at + 4)) != 16 || arg(code.get(at + 8)) != 97 || arg(code.get(at + 12)) != 59) continue;
                m.instructions.set(code.get(at), new InsnNode(Opcodes.ICONST_4));
                ((IntInsnNode) code.get(at + 12)).operand = 96;
                InsnList last = new InsnList();
                last.add(new InsnNode(Opcodes.DUP));
                last.add(new InsnNode(Opcodes.ICONST_3));
                last.add(new IntInsnNode(Opcodes.BIPUSH, 59));
                last.add(new InsnNode(Opcodes.IASTORE));
                m.instructions.insert(code.get(at + 13), last);
                edits++;
            }
        }
        need(edits == 1, "expected one {16,97,59}, found " + edits);
        return write(c);
    }

    static int arg(AbstractInsnNode i) { return ((IntInsnNode) i).operand; }

    static ClassNode read(byte[] in) { ClassNode c = new ClassNode(); new ClassReader(in).accept(c, 0); return c; }

    static MethodNode method(ClassNode c, String name, String desc) {
        MethodNode found = null;
        for (MethodNode m : c.methods) if (m.name.equals(name) && m.desc.equals(desc)) found = m;
        need(found != null, "no " + c.name + "." + name + desc);
        return found;
    }

    static void head(MethodNode m, InsnList h, int stack) {
        m.instructions.insertBefore(m.instructions.getFirst(), h);
        m.maxStack = Math.max(m.maxStack, stack);
    }

    /** if (BabyCam.name(args)) return; */
    static InsnList guard(String name, String desc, AbstractInsnNode... args) {
        InsnList h = new InsnList();
        LabelNode go = new LabelNode();
        for (AbstractInsnNode i : args) h.add(i);
        h.add(new MethodInsnNode(Opcodes.INVOKESTATIC, CAM, name, desc, false));
        h.add(new JumpInsnNode(Opcodes.IFEQ, go));
        h.add(new InsnNode(Opcodes.RETURN));
        h.add(go);
        return h;
    }
    static VarInsnNode iload(int n) { return new VarInsnNode(Opcodes.ILOAD, n); }
    static VarInsnNode aload(int n) { return new VarInsnNode(Opcodes.ALOAD, n); }

    /** Touchpad: while moving the tile, slides are ours. */
    static byte[] cursorPad(byte[] in) {
        ClassNode c = read(in);
        String m = "(Lde/audi/atip/hmi/modelaccess/VirtualButtonModelGUI;", e = "Lde/audi/atip/hmi/event/TouchEvent;", d = "(I" + e + "I)Z";
        head(method(c, "touchPadPressed", m + "III" + e + ")V"), guard("pad", d, iload(3), aload(4), new InsnNode(Opcodes.ICONST_0)), 3);
        head(method(c, "touchPadPositionMoved", m + "IIIII" + e + ")V"), guard("pad", d, iload(5), aload(6), new InsnNode(Opcodes.ICONST_1)), 3);
        head(method(c, "touchPadReleased", m + "III" + e + ")V"), guard("pad", d, iload(3), aload(4), new InsnNode(Opcodes.ICONST_2)), 3);
        return write(c);
    }

    /** Side button, knob turn, knob press and BACK. */
    static byte[] keys(byte[] in) {
        ClassNode c = read(in);
        String k = "Lde/audi/app/terminalmode/keyevents/";
        head(method(c, "updateRotary", "(I)V"), guard("rotary", "(I)Z", iload(1)), 1);
        MethodNode u = method(c, "updateKey", "(" + k + "Key;" + k + "KeyState;)V");
        int edits = 0;
        for (AbstractInsnNode i = u.instructions.getFirst(); i != null; i = i.getNext())
            if (i instanceof MethodInsnNode && ((MethodInsnNode) i).name.equals("knobKey")
                    && ((MethodInsnNode) i).owner.equals("com/luka/carplay/input/CursorPad")) { ((MethodInsnNode) i).owner = CAM; edits++; }
        need(edits == 1, "expected one knobKey call, found " + edits);
        head(u, guard("key", "(" + k + "Key;" + k + "KeyState;)Z", aload(1), aload(2)), 2);
        return write(c);
    }

    static byte[] write(ClassNode c) {
        c.version = Opcodes.V1_4;
        ClassWriter w = new ClassWriter(0);      // stack and locals stay within the stock limits
        c.accept(w);
        return w.toByteArray();
    }

    static void put(ZipOutputStream z, String name, byte[] data, int method, long time) throws IOException {
        ZipEntry e = new ZipEntry(name);
        CRC32 crc = new CRC32();
        crc.update(data);
        e.setTime(time);
        e.setMethod(method);
        e.setSize(data.length);
        e.setCrc(crc.getValue());
        if (method == ZipEntry.STORED) e.setCompressedSize(data.length);
        z.putNextEntry(e);
        z.write(data);
        z.closeEntry();
    }

    public static void main(String[] a) throws Exception {
        byte[] installed = Files.readAllBytes(Paths.get(a[0]));
        need(sha(installed).equals(JAR_SHA), "not the installed 2026-12-26 jar: " + sha(installed));
        int done = 0;
        try (ZipFile in = new ZipFile(a[0]);
             ZipOutputStream out = new ZipOutputStream(new FileOutputStream(a[3]))) {
            long time = in.getEntry(DM).getTime();   // fixed, so the same inputs give the same jar
            for (Enumeration<? extends ZipEntry> en = in.entries(); en.hasMoreElements(); ) {
                ZipEntry e = en.nextElement();
                need(!e.getName().startsWith("com/babycam/"), "already patched: " + e.getName());
                byte[] data = all(in.getInputStream(e));
                if (e.getName().equals(DM)) { data = displayManager(data); done++; }
                else if (e.getName().equals(PAD)) { data = cursorPad(data); done++; }
                else if (e.getName().equals(KEYS)) { data = keys(data); done++; }
                put(out, e.getName(), data, e.getMethod(), e.getTime());
            }
            need(done == 3, "patched " + done + " of 3 classes");
            String[] ours = new File(a[2], "com/babycam").list();
            Arrays.sort(ours);
            for (String n : ours) put(out, "com/babycam/" + n, Files.readAllBytes(Paths.get(a[2], "com/babycam", n)), ZipEntry.DEFLATED, time);
        }
    }
}
