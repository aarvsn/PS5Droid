# DEX runtime and Android framework model (v1.10.0)

This document describes the bytecode engine introduced in v1.10.0, the
framework surface it can exercise, and the exact limits of both. It is the
reference for the `unsupported ...` diagnostics the host CLI prints.

## Pipeline

```
APK -> AndroidManifest.xml (binary XML) -> Activity selection
    -> classes.dex .. classesN.dex -> DEX parser -> ClassPool
    -> Vm (interpreter) + AndroidFramework (HostBridge) -> ActivityResult
```

`src/android/dex_runtime.{h,cpp}` parses DEX 035 images: header validation,
Adler-32 checksum, the six id tables, class definitions, class data, code
items and try/catch handler lists. The parser is bounds-checked; every offset
and size is validated against the file length before use.

`src/android/framework.{h,cpp}` implements the `HostBridge` the interpreter
calls for classes that have no DEX code (the Android framework itself).

`src/android/activity_host.cpp` drives the lifecycle and click loop.

## Instruction subset

Implemented (each has interpreter tests where behaviour is non-trivial):

| Group | Opcodes |
| --- | --- |
| Moves | `move`, `move/from16`, `move/16`, `move-wide*`, `move-object*`, `move-result*`, `move-exception` |
| Constants | `const/4`, `const/16`, `const`, `const/high16`, `const-wide/*`, `const-string`, `const-string/jumbo` |
| Returns | `return-void`, `return`, `return-wide`, `return-object` |
| Unary | `neg-*`, `not-*`, `int-to-*`, `long-to-*`, `float-to-*`, `double-to-*` |
| Binary | `add/sub/mul/div/rem/and/or/xor/shl/shr/ushr` for int, long, float, double; `/2addr` variants |
| Literals | `add-int/lit16`, `rsub-int`, `mul/div/rem/and/or/xor-int/lit16`, `/lit8` variants and shifts |
| Branches | `goto`, `goto/16`, `goto/32`, `if-*`, `if-*z`, `packed-switch`, `sparse-switch` |
| Compare | `cmpl-float`, `cmpg-float`, `cmpl-double`, `cmpg-double`, `cmp-long` |
| Arrays | `new-array`, `array-length`, `aget*`, `aput*`, `fill-array-data` |
| Fields | `iget*`/`iput*` (instance), `sget*`/`sput*` (static, including framework constants) |
| Objects | `new-instance`, `new-array`, `check-cast`, `instance-of`, `throw` |
| Invokes | `invoke-virtual`, `invoke-super`, `invoke-direct`, `invoke-static`, `invoke-interface` (35c and 3rc) |
| Misc | `nop`, `monitor-enter`/`monitor-exit` (single-threaded no-ops) |

Not implemented, with explicit diagnostics: `const-class` (no `Class`
objects), `filled-new-array`/`filled-new-array/range`, `invoke-*`/jumbo
(3rc with more than 255 registers), `const-method-handle`, `const-method-type`,
and any opcode outside the table above.

## Semantics and limits

* Registers are typed at runtime (`int`, `long` (wide), `float`, `double`,
  reference, null). Type mismatches raise a diagnostic that names the method
  and pc; they never silently coerce.
* `float`/`double` values are stored as IEEE-754 bits inside `Value`.
* Division by zero raises `ArithmeticException`; the interpreter catches it
  through the DEX try/catch table and continues at the handler.
* `packed-switch` and `sparse-switch` payloads are validated for alignment,
  size and instruction-boundary targets. Branch targets must land on an
  instruction boundary computed by a linear scan of the method.
* `Limits` (defaults): 2,000,000 instructions per top-level call, 64 nested
  frames, 100,000 heap objects, 1,000,000 heap elements, 1 MiB strings,
  1,000,000 array elements, 8 MiB DEX, 512-byte MUTF-8 strings.
* Static fields are initialised from `encoded_array` static values and shared
  per class in the VM; framework constants (`View.VISIBLE`,
  `ViewGroup.LayoutParams.MATCH_PARENT`, `Intent.ACTION_MAIN`, ...) come from
  the bridge.

## Framework surface

| Area | Supported |
| --- | --- |
| Views | `View`, `ViewGroup`, `TextView`, `Button`, `EditText` (text only), `ImageButton`, `LinearLayout`, `FrameLayout`, `ScrollView` |
| View state | text, id, visibility, enabled, clickable, tag, layout width/height, parent/children |
| Events | `setOnClickListener`, `performClick`, click dispatch from the host loop |
| Activity | `setContentView(View|int)`, `setTitle`, `getTitle`, `findViewById`, `getIntent`, `getPackageName`, `getString`, `finish`, `isFinishing`, `runOnUiThread`, base lifecycle callbacks |
| Data | `Bundle` (int/string/boolean), `Intent` (action, categories, int/string/boolean extras) |
| Text | `String` (length, charAt, equals, concat, substring, startsWith, endsWith, contains, indexOf), `StringBuilder` (append, toString, length, reverse), `String.valueOf`, `Integer.toString/parseInt`, `Boolean.toString` |
| System | `Math.abs/max/min`, `System.currentTimeMillis/nanoTime`, `Log.d/i/w/e/v`, `Toast.makeText/show` (recorded) |

Everything else fails with a message naming the missing capability. Notably
unsupported: `startActivity`, services, broadcasts, `setResult`, resource
lookup for drawables/colours, view measurement (`getWidth`/`getHeight`),
text styling (`setTextSize`, `setTextColor`, `setTypeface`), `setBackgroundColor`,
`setPadding`, `setGravity`, and boxed types (`Integer.valueOf`).

## Resources

`src/android/res_table.{h,cpp}` parses binary XML and `resources.arsc`:

* binary XML: string pool (UTF-8 and UTF-16), element tree with parent/child
  links, typed attribute values, raw string values, intent filters.
* `resources.arsc`: packages, type/key string pools, type specs, type chunks
  with default, sparse and 16-bit offset encodings, per-configuration
  selection. References are followed up to 8 levels; complex (bag) entries
  are rejected with a diagnostic.
* Configuration policy: the default locale is assumed (configurations with a
  language or country are skipped); among the rest the all-zero configuration
  wins, then the highest `sdkVersion`, then the density closest to mdpi.

## Layout inflation

`setContentView(R.layout.x)` resolves the file resource to an APK entry,
parses the binary XML and creates the view tree. Supported attributes:
`id`, `text`, `orientation`, `layout_width`, `layout_height`, `visibility`,
`clickable`, `enabled`. Other attributes are reported once each as
`layout attribute ignored (not modelled): <name>` in the framework
diagnostics. Inflation is implemented but not yet covered by an automated
test; the AXML and `resources.arsc` parsers are tested directly.

## What this is not

* No ART, no JIT, no verifier. The interpreter executes the bytecode it is
  given and validates operands at runtime.
* No `Class` objects, reflection, `java.lang.ClassLoader`, threads inside the
  guest, or JNI.
* No real Android services: no ActivityManager, PackageManager, WindowManager,
  SurfaceFlinger, AudioFlinger or Binder kernel driver.
* No hardware rendering: the host CLI prints the view tree as text and the PS5
  launcher draws that text on the framebuffer.
