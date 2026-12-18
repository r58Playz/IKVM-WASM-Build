import com.sun.jna.Callback;
import com.sun.jna.CallbackReference;
import com.sun.jna.LastErrorException;
import com.sun.jna.Library;
import com.sun.jna.Memory;
import com.sun.jna.Native;
import com.sun.jna.NativeLibrary;
import com.sun.jna.NativeLong;
import com.sun.jna.Platform;
import com.sun.jna.Pointer;
import com.sun.jna.Structure;

import java.util.Arrays;
import java.util.List;

/**
 * Checks build-jna.sh's JNA on the wasm libjnidispatch (ikvmcraft: ?bench&jar=jnatest.jar), or on a desktop JVM
 * (build.sh --host). Prints PASS/FAIL per check and exits 1 if any failed.
 */
public class JnaTest {
    static int failures;
    static int passes;

    // On wasm32: 4-byte pointers, but 16-byte long double (what jnidispatch reports there)
    static final boolean WASM = Native.POINTER_SIZE == 4 && Native.LONG_DOUBLE_SIZE == 16;

    public interface CLib extends Library {
        CLib INSTANCE = Native.load("c", CLib.class);

        int getpid();
        int abs(int value);
        // size_t is a C long on both wasm32 and LP64
        int gethostname(byte[] name, NativeLong len);
        String getenv(String name);
        int setenv(String name, String value, int overwrite);
        double strtod(String s, Pointer end);
        int uname(Utsname buf);
        int access(String path, int mode) throws LastErrorException;
        void qsort(Pointer base, NativeLong count, NativeLong size, Comparator compar);
    }

    public interface Comparator extends Callback {
        int compare(Pointer a, Pointer b);
    }

    // D_DFJI: not one of the closure pool's signatures (tools/native-deps/closure-sigs)
    public interface Unpooled extends Callback {
        double invoke(double a, float b, long c, int d);
    }

    public static class Direct {
        public static native int getpid();
        public static native int abs(int value);

        static {
            Native.register("c");
        }
    }

    // fieldOffset is protected
    public static class TestStructure extends Structure {
        public int offsetOf(String field) {
            return fieldOffset(field);
        }
    }

    @Structure.FieldOrder({"sysname", "nodename", "release", "version", "machine", "domainname"})
    public static class Utsname extends Structure {
        public byte[] sysname = new byte[65];
        public byte[] nodename = new byte[65];
        public byte[] release = new byte[65];
        public byte[] version = new byte[65];
        public byte[] machine = new byte[65];
        public byte[] domainname = new byte[65];
    }

    @Structure.FieldOrder({"a", "b", "c"})
    public static class Aligned extends TestStructure {
        public byte a;
        public long b;
        public int c;
    }

    // JNA 3.x style: no getFieldOrder()/@FieldOrder, the declared order is the layout
    public static class Legacy extends TestStructure {
        public int x;
        public long y;
        public short z;
    }

    // JNA 3.x/4.x style: setFieldOrder in the constructor
    public static class LegacySetOrder extends TestStructure {
        public int second;
        public int first;

        public LegacySetOrder() {
            setFieldOrder(new String[] {"first", "second"});
        }
    }

    interface Check {
        void run() throws Throwable;
    }

    static void check(String name, Check c) {
        try {
            c.run();
            passes++;
            System.out.println("PASS " + name);
        } catch (Throwable t) {
            failures++;
            System.out.println("FAIL " + name + ": " + t);
            t.printStackTrace(System.out);
        }
    }

    static void expect(boolean cond, String what) {
        if (!cond) {
            throw new AssertionError(what);
        }
    }

    static String cstr(byte[] b) {
        int n = 0;
        while (n < b.length && b[n] != 0) {
            n++;
        }
        return new String(b, 0, n);
    }

    @SuppressWarnings("deprecation")
    public static void main(String[] args) {
        System.out.println("JNA " + Native.VERSION + " native " + Native.VERSION_NATIVE + ", POINTER_SIZE " + Native.POINTER_SIZE
                + ", LONG_SIZE " + Native.LONG_SIZE + ", LONG_DOUBLE_SIZE " + Native.LONG_DOUBLE_SIZE + ", wasm " + WASM
                + ", os.arch " + System.getProperty("os.arch") + ", Platform.is64Bit " + Platform.is64Bit());

        check("Native init (jnidispatch version matches)", () -> {
            // Native.<clinit> threw already if jnidispatch's version or API checksum did not match the jar
            expect(Native.VERSION_NATIVE.length() > 0, "VERSION_NATIVE");
            expect(Pointer.SIZE == Native.POINTER_SIZE, "Pointer.SIZE " + Pointer.SIZE);
        });

        check("libc calls through Native.load(\"c\")", () -> {
            expect(CLib.INSTANCE.getpid() > 0, "getpid");
            expect(CLib.INSTANCE.abs(-42) == 42, "abs");
            expect(CLib.INSTANCE.strtod("2.5", null) == 2.5, "strtod");
            byte[] host = new byte[256];
            expect(CLib.INSTANCE.gethostname(host, new NativeLong(host.length)) == 0, "gethostname");
            System.out.println("  hostname " + cstr(host));
            expect(CLib.INSTANCE.setenv("JNATEST_VAR", "value", 1) == 0, "setenv");
            expect("value".equals(CLib.INSTANCE.getenv("JNATEST_VAR")), "getenv");
        });

        check("process handle (NativeLibrary.getProcess) finds libc", () -> {
            expect(NativeLibrary.getProcess().getFunction("getpid").invokeInt(new Object[0]) == CLib.INSTANCE.getpid(), "getpid");
        });

        check("errno through LastErrorException", () -> {
            try {
                CLib.INSTANCE.access("/jnatest/does/not/exist", 0);
                throw new AssertionError("access succeeded");
            } catch (LastErrorException e) {
                expect(e.getErrorCode() == 2, "errno " + e.getErrorCode() + ", expected ENOENT");
            }
        });

        check("Structure with @FieldOrder (uname)", () -> {
            Utsname u = new Utsname();
            expect(CLib.INSTANCE.uname(u) == 0, "uname");
            System.out.println("  uname " + cstr(u.sysname) + " " + cstr(u.release) + " " + cstr(u.machine));
            expect(cstr(u.sysname).length() > 0, "sysname empty");
        });

        check("Structure alignment of a long", () -> {
            Aligned s = new Aligned();
            expect(s.offsetOf("b") == 8, "offset of b " + s.offsetOf("b"));
            expect(s.size() == 24, "size " + s.size());
        });

        check("legacy Structure without field order", () -> {
            Legacy s = new Legacy();
            expect(s.offsetOf("x") == 0 && s.offsetOf("y") == 8 && s.offsetOf("z") == 16, "offsets");
            s.x = 7;
            s.y = 1L << 40;
            s.write();
            expect(s.getPointer().getInt(0) == 7 && s.getPointer().getLong(8) == 1L << 40, "write");
        });

        check("legacy Structure.setFieldOrder", () -> {
            LegacySetOrder s = new LegacySetOrder();
            expect(s.offsetOf("first") == 0 && s.offsetOf("second") == 4, "offsets");
        });

        check("callback round trip (qsort comparator, I_PP)", () -> {
            int[] values = {5, -3, 99, 0, 42, 7};
            Memory m = new Memory(4L * values.length);
            m.write(0, values, 0, values.length);
            CLib.INSTANCE.qsort(m, new NativeLong(values.length), new NativeLong(4), (a, b) -> Integer.compare(a.getInt(0), b.getInt(0)));
            int[] sorted = m.getIntArray(0, values.length);
            Arrays.sort(values);
            expect(Arrays.equals(sorted, values), Arrays.toString(sorted));
        });

        check("direct mapping (Native.register)", () -> {
            expect(Direct.getpid() == CLib.INSTANCE.getpid(), "getpid");
            expect(Direct.abs(-5) == 5, "abs");
        });

        check("a callback signature outside the closure pool", () -> {
            Unpooled cb = (a, b, c, d) -> a + b + c + d;
            try {
                Pointer p = CallbackReference.getFunctionPointer(cb);
                expect(!WASM, "wasm created closure " + p + " for a signature that is not in the pool");
            } catch (UnsatisfiedLinkError e) {
                expect(WASM, "unexpected " + e);
                expect(String.valueOf(e.getMessage()).contains("D_DFJI"), "message does not name the signature: " + e.getMessage());
                System.out.println("  " + e.getMessage());
            }
        });

        check("a library that is not there", () -> {
            try {
                NativeLibrary.getInstance("jnatest-no-such-library");
                throw new AssertionError("loaded");
            } catch (UnsatisfiedLinkError expected) {
            }
        });

        check("JNA 3.x/4.x compatibility members", () -> {
            Memory m = new Memory(16);
            m.setString(0, "abc", false);
            expect("abc".equals(m.getString(0, false)), "Pointer.getString(long, boolean)");
            expect(m.getSize() == 16 && m.isValid(), "Memory.getSize/isValid");
            expect(Platform.isAix() == Platform.isAIX(), "Platform.isAix");
            Native.setPreserveLastError(true);
            expect(Native.getPreserveLastError(), "Native.getPreserveLastError");
        });

        System.out.println(passes + " passed, " + failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
