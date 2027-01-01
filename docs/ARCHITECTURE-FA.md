# معماری RIFT

## اصل طراحی
RIFT پیاده‌سازی مستقل و مرحله‌ای مسیر اجرای گرافیکی است:
1. Vulkan Frontend: Instance/Device، dispatch و رابط Vulkan ICD.
2. Shader Frontend: اعتبارسنجی SPIR-V، استخراج reflection و lowering به IR مستقل.
3. RIFT IR و Compiler: semantics نوعی، memory/effect model، بهینه‌سازی‌های اثبات‌پذیر و code generation.
4. Execution Graph: وابستگی منابع، همگام‌سازی و عمر اشیا.
5. A840 Hardware Backend: حافظه، صف‌ها، command submission و قابلیت‌های اختیاری Tile/HPM.
6. Android Host Integration: بسته‌بندی لانچر، بارگذاری و Telemetry.

## زبان‌ها
- C++20 و Android NDK/Clang: هستهٔ Driver، Runtime، IR، مدیریت منابع و KGSL.
- C-compatible ABI: مرز بارگذاری و UAPI.
- Rust: ابزارهای آفلاین، اعتبارسنج بسته‌ها، تحلیل گزارش و تست‌های کمکی.
- Slang: فقط برای Shader/Kernelهایی که خود RIFT می‌نویسد و به SPIR-V کامپایل می‌شوند.
- SPIRV-Tools: Parser/Validator؛ semantics و optimizer مستقل در RIFT می‌مانند.

## IR و semantics فعلی
IR از نوع SSA با نوع‌های u32، bool و f32 است. عملیات صحیح و Boolean شامل پارامتر و ثابت، جمع/تفریق/ضرب، AND/OR/XOR، مقایسه‌های unsigned، منطق Boolean و select هستند. subset شناور فعلی شامل FAdd/FSub/FMul/FNegate روی f32 است.

مقادیر bool باید در مرز پارامتر صفر یا یک باشند. عملیات u32 با wrap پیمانه‌ای 2^32 تعریف می‌شوند. بهینه‌ساز روی integer/Boolean شامل constant folding، algebraic simplification، CSE و DCE است. عملیات f32 به‌صورت raw IEEE-754 binary32 ذخیره و اجرا می‌شوند؛ فعلاً float folding، algebraic rewrite، reassociation، contraction و CSE روی عملیات float ممنوع است و فقط DCE انجام می‌شود.

## SPIR-V frontend فعلی
- validate_module ماژول را با target environment برابر Vulkan 1.4 اعتبارسنجی و capabilities، entry points، interface IDs و workgroup size را reflect می‌کند.
- lower_scalar_function یک تابع نام‌دار را انتخاب می‌کند و زیرمجموعهٔ pure scalar روی u32/bool/f32 را از یک basic block به IR پایین می‌آورد.
- پشتیبانی: function parameters، constants، OpIAdd، OpISub، OpIMul، bitwise ops، OpIEqual، OpULessThan، boolean ops، OpSelect، OpFAdd، OpFSub، OpFMul، OpFNegate و terminatorهای ساده.
- IDهای SPIR-V به‌عنوان IDهای SSA نگه‌داری می‌شوند. Constants به entry block منتقل می‌شوند تا dominance برای تمام استفاده‌ها برقرار باشد؛ incomingهای phi پس از parse کامل resolve می‌شوند تا تعریف‌های back-edge هم پوشش داده شوند.
- IR خروجی با rift::ir::verify اعتبارسنجی می‌شود.
- هر دستور پشتیبانی‌نشده با diagnostic رد می‌شود و خروجی ناقص برگردانده نمی‌شود.
- ID bound هدر پیش از validator به سقف ایمنی سیاستی ۱٬۰۴۸٬۵۷۶ محدود است تا ماژول با IDهای پراکنده و بسیار بزرگ باعث تخصیص حافظهٔ نامتناسب نشود.

**محدودیت عمدی:** signed/64-bit integer، float غیر از f32 scalar محدود، vector، pointer، memory, atomic, barrier, subgroup و CFG چندبخشی هنوز پشتیبانی نمی‌شوند. اضافه‌کردن این‌ها به‌ویژه memory/control flow نیازمند effect model و semantics دقیق است؛ CSE/DCE فعلی فقط برای دستورهای pure صحیح است.

## رفت‌وبرگشت SPIR-V
`emit_cfg_module` همچنان برای round-trip ساختاری ماژول SPIR-V Vulkan 1.4 با entry بی‌اثر به‌کار می‌رود. مسیر جدید `emit_cfg_compute_module` محدودیت را یک گام جلو می‌برد: برای GraphFunction با یک پارامتر u32 و خروجی u32، یک wrapper اجرایی Vulkan 1.1/SPIR-V 1.3 می‌سازد که helper را با `OpFunctionCall` فراخوانی می‌کند و نتیجه را در StorageBuffer می‌نویسد. این مسیر روی Host با SPIRV-Tools اعتبارسنجی می‌شود و در APK آزمایشی به اجرای واقعی Vulkan متصل شده است؛ تأیید اجرای آن روی Adreno 840 هنوز نیازمند گزارش دستگاه است. این هنوز codegen ماشین A840 یا ICD مستقل نیست.

## مدل CFG و SSA چندبخشی
`GraphFunction` شامل basic blockها، phi nodeها و terminatorهای branch/conditional-branch/switch/return است. `verify_cfg` predecessorها، reachability، تطابق دقیق ورودی‌های phi با predecessorها، یکتایی SSA ID، نوع operand و dominance را بررسی می‌کند؛ loop-carried phi هم در importer و evaluator پوشش تست دارد.

`optimize_cfg` ابتدا constant folding محافظه‌کارانهٔ u32/bool را از راه worklist وابستگی‌ها انجام می‌دهد و سپس `eliminate_dead_values` را اجرا می‌کند. F32 و phiها constant-fold نمی‌شوند و switch/control-flow ساده‌سازی نمی‌شود. `eliminate_dead_values` یک pass گرافی مستقل است: از شرط شاخه‌ها و مقادیر بازگشتی به عقب حرکت می‌کند، dependencies را دنبال می‌کند و incomingهای phi را روی predecessor edge مربوطه علامت می‌زند. پارامترهای تابع را برای حفظ signature نگه می‌دارد. pass قبل و بعد از تغییر verifier را اجرا و روی شکست، ورودی را بدون mutation نگه می‌دارد. این pass فقط به‌دلیل pure بودن تمام opcodeهای فعلی مجاز است؛ با اضافه‌شدن memory/effect باید effect model تعریف شود. optimizer خطی `Function` روی `GraphFunction` اجرا نمی‌شود.

## قرارداد شناور f32
فقط binary32 scalar وارد IR می‌شود و بیت‌های مقدار بدون reinterpretation عددی در Immediate ذخیره می‌شوند. `OpFAdd`، `OpFSub`، `OpFMul` و `OpFNegate` به opcodeهای مستقل نگاشت می‌شوند. تا زمان مدل‌کردن Float Controls، denormal، NaN، rounding و precision decorations، هیچ تبدیل جبری روی این دستورها مجاز نیست.

## مسیر سخت‌افزار
KGSL یک Backend هدف است، نه فرض قطعی. Probe v3 بازکردن node، query مشخصات، ساخت/حذف یک context خالی Vulkan با flagهای PREAMBLE و NO_GMEM_ALLOC و تخصیص/آزادسازی buffer ۴ KiB را می‌سنجد. هیچ mmap، write، submission یا Vulkan Instance/Device انجام نمی‌شود. نتیجهٔ هر مرحله مستقل ثبت می‌شود و موفقیت این مراحل به معنی پشتیبانی از command submission یا اجرای workload نیست. هر مرحلهٔ بعدی نیازمند تأیید جداگانهٔ UAPI، SELinux و permissionهای همان firmware است.

## حافظه Tile/HPM
قابل تخصیص بودن حافظهٔ داخلی باید از خود Runtime/Driver کشف شود. ظرفیت، alignment، extension و محدودهٔ اعتبار داده به‌صورت ثابت فرض نمی‌شود.

## استقلال از Mesa
کد RIFT به Mesa/Turnip لینک نمی‌شود و از سورس یا پچ آن کپی نشده است. مشخصات عمومی Vulkan، Android و KGSL مبنای پیاده‌سازی مستقل هستند.

## Heterogeneous compute fabric (initial contract)

RIFT now defines a backend-neutral execution contract for CPU, Vulkan GPU and optional Qualcomm Hexagon/HTP providers. Work is routed by workload compatibility, exact feature requirements, resource sizes and an estimated end-to-end cost including launch, transfer, execution and synchronization. The NPU is not a graphics rasterizer, and graphics work is never silently redirected to it. QNN/QAIRT is a possible provider implementation, not a dependency of the RIFT core.

Providers must report actual capabilities and estimate costs for the request's concrete memory domains. The router rejects malformed resource handles, incompatible precision/features, unavailable providers, invalid estimates and candidates that miss a hard deadline. Submission is single-shot: a provider error is not automatically retried on another accelerator because the first provider may have partially accepted work.

This is a host-tested execution-fabric contract, not yet a QNN backend, shared-memory importer, Vulkan ICD or proof that the target phone exposes an application-accessible Hexagon runtime. A device provider is marked available only after runtime discovery, permissions, buffer interoperability, execution and correctness checks pass on-device.

## Cross-accelerator execution DAG (first implementation)

The runtime execution planner compiles nodes into a deterministic DAG. Explicit dependencies are combined with byte-range hazards: read-after-write, write-after-read and write-after-write. Read/read pairs and disjoint byte ranges remain independent. Cross-domain dependencies carry visibility metadata and request a transfer when neither side uses the shared-memory domain. A stable Kahn traversal emits parallel waves; cyclic or malformed graphs fail closed.

The current implementation is a host-side planning primitive. It does not yet record Vulkan command buffers, invoke QNN, allocate/import shared buffers, or execute waves. Backend dispatch remains the responsibility of the provider/runtime integration. Resource IDs are opaque logical identities and must be assigned consistently by a future Vulkan/resource frontend.

## Strict CPU / translator boundary

RIFT is not an x86/x86-64-to-ARM dynamic binary translator and will not reproduce FEX, Box64, Cross86, Wine, Proton, or a native game CPU runtime. No game guest instruction stream is accepted or translated by the RIFT CPU backend. Existing platform translators remain responsible for game CPU execution and are not replaced or forked by this project.

The RIFT CPU backend is restricted to RIFT-owned host work: shader parsing/compilation, graph analysis, scheduling, cache management, workload preparation and validation. Graphics execution is handled through the RIFT Vulkan/GPU path. Optional NPU providers may run suitable auxiliary inference workloads, not guest CPU instructions or rasterization. This boundary is a project invariant.
