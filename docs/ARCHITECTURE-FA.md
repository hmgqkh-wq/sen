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
KGSL یک Backend هدف است، نه فرض قطعی. پروب فعلی علاوه بر خواندن propertyها، مسیر direct KGSL را جداگانه آزمایش می‌کند: تخصیص و mmap با GPUMEM_ALLOC_ID، بررسی آدرس با GPUMEM_GET_INFO، cache clean/invalidate، ساخت context نوع Vulkan، سپس در صورت تطبیق chip_id با Adreno 840 ساخت stream هفت‌dword شامل CP_NOP، CP_MEM_WRITE و CP_WAIT_MEM_WRITES. فرمان نوشتن فقط به بافر متعلق به خود پروب اشاره می‌کند؛ پس از submit، انتظار timestamp، invalidate و مقایسهٔ مقدار readback انجام می‌شود. تعداد descriptorهای هر submission نیز با سقف KGSL_MAX_NUMIBS=2000 در کرنل OnePlus کنترل می‌شود؛ در مسیر modern، descriptorهای IB و memory-list هر دو در numcmds جمع می‌شوند. این یک smoke test برای command processor و مسیر GPU-memory write/readback است، نه اجرای Shader، Draw، Dispatch یا workload بازی. Validator اختصاصی پروب فقط توالی سه‌packet CP_NOP، CP_MEM_WRITE و CP_WAIT_MEM_WRITES را می‌پذیرد و بررسی می‌کند نوشتن ۳۲بیتی کاملاً در محدودهٔ بافر متعلق به RIFT باشد. پروب v12 روی OnePlus 15 / Adreno 840 اجرا شده و تطبیق sentinel پس از تکمیل timestamp، اجرای واقعی CP_MEM_WRITE را تأیید می‌کند؛ جزئیات در `docs/A840-DEVICE-VALIDATION-FA.md` است. این آزمون همچنان فقط command processor و GPU-memory readback را اثبات می‌کند، نه native shader execution یا Dispatch. قرارداد cache صریح است: submit هیچ cache-clean خودکاری روی memory list انجام نمی‌دهد؛ caller باید بازه‌های نوشته‌شده توسط CPU را پیش از ارسال sync_to_gpu کند و پس از انتظار timestamp، بازه‌های خروجی GPU را با sync_from_gpu برای CPU قابل مشاهده کند. قرارداد OnePlus KGSL یک نکتهٔ مهم دارد: EPROTO پس از تخصیص timestamp و قرارگرفتن draw object در صف به‌عنوان وضعیت پذیرفته‌شده اما context-faulted برمی‌گردد؛ Runtime منابع را نگه می‌دارد، timestamp را منتظر می‌ماند و این وضعیت را جداگانه در گزارش ثبت می‌کند. در این حالت KGSL مالک draw object و timestamp است، اما ممکن است ringbuffer work را به‌دلیل fault قبلی اجرا نکند. بنابراین پذیرش در صف نرم‌افزاری و پایان wait timestamp به‌تنهایی اثبات اجرای سخت‌افزار نیست؛ فقط تطابق readback با sentinel اجرای CP_MEM_WRITE را ثابت می‌کند. پروب اکنون uname release/version/machine کرنل جاری را نیز گزارش می‌کند تا شاخهٔ منبع قابل انطباق باشد. مسیر KGSL نیز Vulkan Instance/Device مستقل نمی‌سازد. هر ادعای اجرای سخت‌افزاری به گزارش همان نسخه روی دستگاه نیاز دارد.

## حافظه Tile/HPM
قابل تخصیص بودن حافظهٔ داخلی باید از خود Runtime/Driver کشف شود. ظرفیت، alignment، extension و محدودهٔ اعتبار داده به‌صورت ثابت فرض نمی‌شود.

## استقلال از Mesa
کد RIFT به Mesa/Turnip لینک نمی‌شود و از سورس یا پچ آن کپی نشده است. مشخصات عمومی Vulkan، Android و KGSL مبنای پیاده‌سازی مستقل هستند.

## Vulkan resource execution DAG

The Vulkan runtime planner compiles graphics commands into a deterministic execution DAG. Explicit dependencies are combined with byte-range hazards: read-after-write, write-after-read and write-after-write. Read/read pairs and disjoint byte ranges remain independent. Host/GPU dependencies carry visibility metadata and request a transfer when neither side uses an importable shared-memory allocation. A stable Kahn traversal emits parallel waves; cyclic or malformed graphs fail closed.

The current implementation is a host-side planning primitive. It does not yet record Vulkan command buffers, allocate/import shared buffers, or execute waves. Resource IDs are opaque logical identities and must be assigned consistently by the future Vulkan resource frontend. The planner is scoped to the eventual RIFT ICD; it does not define an NPU API.

## Strict CPU / translator boundary

RIFT is not an x86/x86-64-to-ARM dynamic binary translator and will not reproduce FEX, Box64, Cross86, Wine, Proton, or a native game CPU runtime. No game guest instruction stream is accepted or translated by the RIFT CPU backend. Existing platform translators remain responsible for game CPU execution and are not replaced or forked by this project.

The RIFT CPU backend is restricted to RIFT-owned host work: shader parsing/compilation, graph analysis, scheduling, cache management, workload preparation and validation. Graphics execution is handled through the RIFT Vulkan/GPU path. NPU support is outside the current product scope. Do not implement it unless a target host exposes a verified NPU dispatch contract that RIFT can actually consume. This boundary is a project invariant.


## Host-consumable product contract

RIFT ships a complete Vulkan ICD, not merely a Vulkan API layer. A layer alone does not satisfy the custom-driver package contracts used by the target hosts.

- Peanuts Native: Android ARM64/Bionic driver ZIP with root-level meta.json and the exact libraryName shared object. Acceptance requires the host Vulkan 1.3, memory-map, graphics self-test and per-game loading checks.
- DroidDeck: distinct Android ARM64/Bionic and Linux ARM64/glibc builds, each with the appropriate WSI and metadata, indexed by the host manifest.json. An Android-only driver is not a DroidDeck release.
- GameHub: no verified public arbitrary-driver ZIP-import contract. Do not advertise compatibility until the exact GameHub build loads the RIFT ICD through its real driver path and reports it active.
- The probe APK is internal QA only, not a driver deliverable.

CPU guest translation remains with the host (FEX/Box64/Cross86 or native build pipeline). NPU/QNN is deferred until a target host provides a real, testable integration surface.


### Resource allocation contract for the Vulkan execution graph

Each logical resource is declared exactly once with a nonzero allocation size and a memory model:

- `host_only`: accessed only by the host.
- `device_only`: accessed only by the Vulkan device.
- `imported_shared`: the host and Vulkan device use the same imported backing; cross-domain hazards require visibility synchronization but no copy.
- `mirrored`: host and device have distinct backing stores; a cross-domain write/read or write/write hazard requires an explicit transfer as well as visibility synchronization.

Every access must reference a declared resource, fit entirely inside its allocation, and use a domain permitted by that memory model. Invalid declarations and out-of-range accesses fail closed before any schedule is returned. This distinguishes the execution agent from the resource's physical sharing contract; it avoids assuming that a host/device domain change always means a data copy.

This remains a host-side planning primitive. It still does not record Vulkan barriers, queue-family ownership transfers, image-layout transitions, command buffers, or submissions. Those are required before it can be connected to the ICD runtime.


### Conservative scheduling for unmodeled side effects

A graph node defaults to `conservative_order`. Unless the frontend explicitly marks both adjacent nodes as `complete_effects`, the compiler adds an insertion-order edge between them. This prevents reordering across commands whose observable effects are not yet represented in the resource model, such as queries, timestamps, transform feedback, presentation state, or external synchronization. Parallel waves are therefore an opt-in optimization, not an assumption derived solely from disjoint memory ranges. The frontend may opt in only after it has captured every observable effect and dependency for the node.

 
## Android ICD proxy (initial host-loadable backend)

The Android product target is a loader-consumable Vulkan ICD shared library, packaged as a flat AdrenoTools ZIP containing libvulkan_rift.so, its matching libc++_shared.so dependency and meta.json. The initial proxy dynamically loads Qualcomm's existing Adreno vendor ICD from the Android vendor linker namespace, negotiates the downstream loader/ICD interface, forwards instance/device entry points, and tracks Vulkan command-buffer lifetime. Its first conservative optimization omits only a consecutive duplicate vkCmdBindPipeline with the same bind point and pipeline in one tracked command buffer. State is invalidated on command-buffer begin/reset/free, command-pool reset/destroy, secondary-command execution and pipeline destruction.

This proxy does not contain a native Adreno instruction backend and does not replace Qualcomm's shader compiler. Its product value is a host-consumable RIFT dispatch/interception point that can grow into verified compiler/runtime optimizations while preserving the system driver's hardware interface. The Qualcomm vendor library path and successful forwarding must be verified on the target device; APK/CI success is not proof of a working ICD.


## گردآوری آفلاین مرجع Shader — بدون وابستگی Runtime

در نسخه‌های تشخیصی، اگر درایور دستگاه `VK_KHR_pipeline_executable_properties`
را پشتیبانی کند، RIFT می‌تواند نام executable، آمار و internal representation
را از یک pipeline تشخیصی جداگانه بخواند. این pipeline نه Submit می‌شود و نه
برای زمان‌سنجی استفاده می‌شود. payloadهای دریافت‌شده در JSON با سقف مشخص و
به‌صورت Base64 ذخیره می‌شوند؛ ابزار
`tools/extract_pipeline_representations.py` علاوه بر payloadهای vendor،
ماژول SPIR-V دقیق RIFT را نیز کنار آن‌ها استخراج می‌کند و SHA-256 و مسیر JSON
را در manifest ثبت می‌کند. این اتصال منبع/خروجی برای آزمایش‌های تفاضلی لازم است.

این خروجی‌ها فقط **vendor-provided reference data** هستند. اسم representation،
نوع متنی/باینری و حتی نام‌هایی مانند assembly به‌تنهایی ثابت نمی‌کنند که
payload، ISA ماشین Adreno 840 است. تحلیل باید ابتدا format، مرزبندی instruction،
relocation، metadata و ارتباط با SPIR-V کنترل‌شده را اثبات کند. ابزار استخراج
عمداً همهٔ payloadها را opaque نگه می‌دارد و هیچ داده‌ای را به‌عنوان ISA
طبقه‌بندی نمی‌کند.

هدف این مسیر ساخت یک corpus تفاضلی از Shaderهای کوچک و کنترل‌شده است؛ هر
نمونه فقط یک قابلیت را تغییر می‌دهد تا اثر آن بر representation قابل مقایسه
باشد. این کار یک ابزار تحقیق آفلاین است و هیچ کتابخانه، compiler یا اجرای
Vulkan Qualcomm را به Runtime نهایی RIFT اضافه نمی‌کند. Backend نهایی باید
از IR خود RIFT، کد ماشین سازگار با A840 تولید کند و بدون کامپایلر
userspace Qualcomm اجرا شود.
