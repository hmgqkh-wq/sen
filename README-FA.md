# RIFT A840

**Render-Intent Fusion & Temporal Execution — موتور مستقل گرافیکی برای Adreno 840**

RIFT با هدف ساخت یک پیاده‌سازی مستقل Vulkan برای Adreno 840 توسعه می‌یابد؛ نه یک شاخه یا بازبسته‌بندی دیگر از Mesa/Turnip. این شاخه سورس اجرایی Mesa/Turnip را به‌عنوان پایه استفاده نمی‌کند. RIFT هنوز درایور Vulkan کامل نیست و نباید به‌عنوان جایگزین Turnip نصب شود.

## وضعیت فعلی

- [x] شاخهٔ مستقل با درخت فایل پاک از A8xx ایجاد شد.
- [x] هستهٔ IR از نوع SSA با نوع‌های u32، bool و f32 و پارامترهای تابع اضافه شد.
- [x] Verifier نوعی و بهینه‌ساز scalar شامل constant folding، algebraic simplification، CSE و DCE اضافه شد.
- [x] آزمون‌های تفاضلی با seed ثابت برای هم‌ارزی optimizer اضافه شدند: ۲۰٬۰۰۰ ورودی u32 و ۱۰٬۰۰۰ ورودی f32.
- [x] صف رخداد SPSC کم‌هزینه و آزمون هم‌زمانی اضافه شد.
- [x] SPIRV-Tools و SPIRV-Headers با commitهای دقیق برای Host و Android اضافه شدند.
- [x] اعتبارسنجی SPIR-V با قواعد Vulkan 1.4 و reflection برای capability، entry point و workgroup size.
- [x] دو مسیر مستقل SPIR-V lowering: مسیر خطی تک-basic-block و مسیر CFG برای branch/selection/loop/switch/phi در scalar subset.
- [x] دو مسیر SPIR-V emission: ماژول کمکی برای round-trip و wrapper اجرایی Vulkan 1.1 که تابع u32 در GraphFunction را با OpFunctionCall اجرا و خروجی را در StorageBuffer می‌نویسد؛ اعتبارسنجی SPIR-V و تست میزبان دارد.
- [x] CFG verifier با reachability، dominance و بررسی edge-useهای phi؛ CFG DCE با حفظ signature و fail-atomic.
- [x] ساخت کتابخانه‌های استاتیک ARM64 برای Android از طریق NDK.
- [x] APK امکان‌سنجی KGSL v3: خواندن DEVICE_INFO، ساخت/حذف context و تخصیص/آزادسازی حافظه؛ این مراحل پایه روی OnePlus 15 تأیید شدند.
- [x] پروب مستقیم KGSL v11/v12: اجرای CP_NOP + CP_MEM_WRITE + CP_WAIT_MEM_WRITES به بافر متعلق به RIFT، انتظار timestamp و تطبیق readback؛ اجرای واقعی روی OnePlus 15 / Adreno 840 با مقدار `0xa840c0de` تأیید شد. این تأیید فقط مسیر CP و GPU-memory write/readback است، نه اجرای Shader.
- [x] APK اجرای Compute در Vulkan: ساخت Instance/Device/Pipeline، ارسال فرمان و readback صحیح 0xA840؛ روی Adreno 840 تأیید شد.
- [x] نسخهٔ 0.5: batch محدود ۶۴ dispatch و timestamp query سخت‌افزاری در صورت پشتیبانی صف.
- [x] مسیر آزمایشی v0.6: ساخت GraphFunction، اجرای CFG optimizer، تولید SPIR-V اجرایی و اتصال آن به Vulkan Compute؛ تست میزبان موفق، تأیید واقعی روی گوشی هنوز در انتظار است.
- [ ] بنچمارک‌های مستقل ALU، حافظه و الگوهای دسترسی همراه با کنترل صحت و تکرارپذیری.
- [x] استخراج provenance برای خواندن/نوشتن u32 در Uniform/StorageBuffer با descriptor set/binding، Offset، ArrayStride و dynamic index؛ loadها opaque می‌مانند و storeها در effect-SSA جانبی نگه‌داری می‌شوند.
- [x] effect token chain و memory-phi در CFG، به‌همراه verifier؛ access qualifierهای NonReadable/NonWritable و scope/mask مربوط به OpMemoryBarrier و OpControlBarrier حفظ می‌شوند.
- [ ] اجرای واقعی memory operationها و barrierها، atomics، alias analysis، robustness و backend مستقل A840 هنوز پیاده‌سازی نشده است.
- [x] پروفایل هدف مستقل Adreno 840 با قیود Compute/Graphics؛ GMEM فقط از KGSL runtime خوانده می‌شود و ثابت hardcode نشده است.
- [x] اولین backend کاندید Cat2 برای ALU اسکالر u32/f32 با linear-scan GPR allocation؛ فقط آفلاین، با bit-packing round-trip داخلی و بدون اجرای KGSL.
- [ ] استفاده از پروفایل در cost model، register-pressure/occupancy و launch scheduling؛ هنوز نیازمند مدل‌سازی و اعتبارسنجی workload است.
- [ ] Vulkan Frontend/ICD، runtime و backend تولید کد اختصاصی A840؛ هنوز پیاده‌سازی نشده‌اند.

## ساختار

- include/rift و src: هستهٔ C++20 مستقل.
- include/rift/spirv و src/spirv: اعتبارسنجی، reflection و lowering محدود SPIR-V.
- app/kgsl-probe: اپ Android/ARM64 برای آزمون KGSL، اجرای Vulkan Compute، timestamp query و اجرای Shader تولیدشده از IR خود RIFT.
- tests/fuzz-corpus: پنج seed معتبر برای scalar integer، scalar binary32، CFG diamond، CFG loop و CFG switch؛ Fuzzer مسیر validator، lowering خطی/گرافی، optimize_cfg و emitter را هدف می‌گیرد.
- tests: تست‌های IR، optimizer، SPIR-V، lowering، SPSC و امکان‌سنجی پلتفرم.
- docs: معماری، محدودیت‌های Android و معیارهای پذیرش.
- tools/extract_pipeline_representations.py: استخراج آفلاین internal representationهای Vulkan با manifest و SHA-256؛ داده‌ها opaque می‌مانند و وابستگی Runtime نیستند.
- .github/workflows/rift-ci.yml: ساخت و آزمون Host و ARM64 در GitHub Actions.

## وابستگی‌های SPIR-V

نسخه‌های upstream در CMake با SHA کامل قفل شده‌اند:
- KhronosGroup/SPIRV-Headers: ce4f29cd5a7b810166292fcf2bb0f7fb9918c60e
- KhronosGroup/SPIRV-Tools: 4276f839c27e956aa71fe0e509b149070c3bfcfa

SPIRV-Tools برای parser/validator و API رسمی استفاده می‌شود. IR و optimizer اختصاصی RIFT باقی می‌مانند؛ هیچ کد Mesa/Turnip وارد RIFT نشده است.

## ساخت Host

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure
    ./build/rift-inspect

برای fuzzing با Clang، هدف مجزای rift_spirv_fuzz، کد validator، lowering خطی و گرافی، CFG optimizer و SPIR-V emitter را با پوشش libFuzzer می‌سازد و کتابخانهٔ عادی RIFT را تغییر نمی‌دهد. Corpus پنج ماژول معتبر scalar u32/f32 و CFG diamond/loop/switch دارد:

    cmake -S . -B build-fuzz -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DRIFT_BUILD_FUZZERS=ON
    cmake --build build-fuzz --target rift-fuzz-spirv
    ./build-fuzz/rift-fuzz-spirv tests/fuzz-corpus

## ساخت Android ARM64

    ANDROID_NDK_HOME=/path/to/android-ndk ./scripts/build-android.sh

اسکریپت کتابخانه‌های librift_core.a، librift_spirv.a و libSPIRV-Tools.a را به‌همراه headerهای عمومی RIFT در build-android/dist/ قرار می‌دهد. این آرشیوها کتابخانه‌های داخلی‌اند، نه یک Vulkan driver قابل‌نصب.

## SPIR-V frontend و lowering فعلی

تابع rift::spirv::validate_module ماژول را در محیط Vulkan 1.4 اعتبارسنجی می‌کند و header، capabilityها، entry pointها، interface IDها و workgroup size را گزارش می‌دهد.

تابع `rift::spirv::lower_scalar_function(words, name)` پس از اعتبارسنجی کامل ماژول، تابعی را با نام OpName یا OpEntryPoint پیدا می‌کند و زیرمجموعهٔ pure scalar را در یک basic block به `rift::ir::Function` تبدیل می‌کند. تابع `rift::spirv::lower_scalar_cfg_function(words, name)` همان subset scalar را به `GraphFunction` با branch، conditional branch، `OpSwitch` روی selector از نوع u32، selection/loop merge، `OpPhi` و return terminatorها تبدیل می‌کند. چند case که به یک بلوک می‌روند، یک predecessor گرافی محسوب می‌شوند و phi برای آن بلوک فقط یک ورودی دارد. هر دو مسیر IDهای SPIR-V را حفظ می‌کنند و verifier مربوط به IR را اجرا می‌کنند.

هر opcode خارج از subset پشتیبانی‌شده، حافظه، pointer، vector، call و float غیر از binary32 scalar رد می‌شود و هیچ IR ناقصی برگردانده نمی‌شود. `OpSwitch` فعلی فقط selector از نوع unsigned 32-bit را می‌پذیرد؛ switchهای 64-bit یا signed پشتیبانی نمی‌شوند. CFG فعلی تمام بلوک‌های تابع را reachable می‌خواهد. مقادیر f32 به‌صورت raw IEEE-754 binary32 نگه‌داری می‌شوند؛ optimization شناور فقط DCE است و folding/reassociation/contraction/CSE انجام نمی‌شود. CFG DCE فقط روی دستورهای pure فعلی اجرا می‌شود و به‌صورت edge-aware مصرف‌کننده‌های phi را دنبال می‌کند. برای جلوگیری از مصرف غیرعادی حافظه، ID bound هدر SPIR-V پیش از validator به سقف سیاستی ۱٬۰۴۸٬۵۷۶ محدود شده است. این هنوز shader compiler کامل یا GPU code generator نیست.

## معنای IR فعلی

IR تک‌تعریفی SSA است. `Function` برای یک basic block و `GraphFunction` برای چند basic block، edge و phi node استفاده می‌شود. محاسبات u32 با wrap پیمانه‌ای 2^32 تعریف شده‌اند. Booleanهای پارامتر در مرز تابع باید canonical و برابر صفر یا یک باشند. همهٔ opcodeهای فعلی pure هستند؛ Load/Store، atomic، barrier و اثرات حافظه هنوز مدل نشده‌اند. `eliminate_dead_values(GraphFunction&)` حذف کد مردهٔ گرافی را با دنبال‌کردن phi edgeها انجام می‌دهد؛ بهینه‌ساز خطی روی GraphFunction اجرا نمی‌شود.

## آزمون دسترسی KGSL روی گوشی

پروب فعلی `/dev/kgsl-3d0` را با حالت read/write باز می‌کند و propertyهای KGSL، از جمله chip_id، وضعیت MMU و مشخصات GMEM را می‌خواند. مسیر مستقیم Runtime جداگانه GPUMEM_ALLOC_ID/GET_INFO، mmap، cache clean/invalidate و چرخهٔ Context را آزمایش می‌کند. در نسخهٔ v11، اگر شناسهٔ تراشه دقیقاً Adreno 840 باشد، پروب یک stream هفت‌dword Type-7 شامل CP_NOP، CP_MEM_WRITE و CP_WAIT_MEM_WRITES به بافر خروجی متعلق به خودش می‌فرستد؛ validator سخت‌گیرانه فقط همین سه packet را به همین ترتیب می‌پذیرد، opcodeهای دیگر را رد می‌کند و آدرس نوشتن ۳۲بیتی را داخل همان allocation کنترل می‌کند؛ بعد از انتظار تکمیل writeهای حافظه و timestamp، داده را invalidate و مقدار مورد انتظار را با CPU مقایسه می‌کند. این فقط آزمون مسیر command processor و نوشتن GPU در حافظه است، نه اجرای Shader یا بازی. گزارش یک‌بارهٔ دستگاه روی OnePlus 15 با chip_id برابر `0x44050a31` اجرای packet، بازنشستگی timestamp و تطبیق sentinel برابر `0xa840c0de` را تأیید کرده است؛ جزئیات و مرز ادعاها در [گزارش اعتبارسنجی دستگاه](docs/A840-DEVICE-VALIDATION-FA.md) ثبت شده‌اند. این نتیجه هیچ ادعایی دربارهٔ اجرای native shader، draw/dispatch یا FPS ایجاد نمی‌کند. اگر کرنل EPROTO بدهد، این به‌معنی شکست قطعی ارسال نیست: فرمان ممکن است با timestamp در صف قرار گرفته باشد ولی context قبلاً fault داشته باشد؛ RIFT منابع را تا بازنشستگی timestamp نگه می‌دارد و این حالت را جداگانه گزارش می‌کند. مسیر KGSL هیچ Vulkan Instance/Device مستقلی ایجاد نمی‌کند و این ابزار صرفاً QA داخلی است.

## اصول پروژه

1. هیچ کد Mesa/Turnip به‌عنوان پایهٔ اجرایی RIFT وارد این شاخه نمی‌شود.
2. Vulkan و KGSL فقط از رابط‌های مستند و قابلیت‌های واقعاً کشف‌شدهٔ دستگاه استفاده می‌کنند.
3. بهینه‌سازی Shader باید معنا و صحت تعریف‌شده داشته باشد؛ تغییر تصویر یا حذف تقریبی کار ممنوع است.
4. ادعای عملکرد فقط با A/B روی همان دستگاه، همان صحنه، همان تنظیمات و شرایط حرارتی کنترل‌شده پذیرفته می‌شود.
5. ابزار تشخیص پایه باید داخل خود RIFT باشد و به Root، Shizuku یا استخراج دستی لاگ نیاز نداشته باشد.
6. RIFT تا زمان پیاده‌سازی ICD و عبور از آزمون‌های سازگاری، درایور Vulkan کامل معرفی نمی‌شود.

## دستگاه هدف

پروفایل توسعه: OnePlus 15، Android 17، ABI نوع arm64-v8a و Adreno 840 با شناسهٔ گزارش‌شدهٔ 0xffff44050A31. این مقادیر هدف توسعه‌اند و به‌تنهایی دسترسی سخت‌افزاری را ثابت نمی‌کنند.

## محدودهٔ قطعی پروژه

RIFT مترجم CPU بازی نیست و قرار نیست جایگزین FEX، Box64، Cross86 یا ترجمهٔ بومی Peanuts شود. CPU فقط برای اجرای کارهای داخلی RIFT مانند کامپایل Shader، تحلیل گراف، زمان‌بندی و مدیریت Cache به کار می‌رود. اجرای کد CPU بازی بر عهدهٔ مترجم یا Runtime میزبان باقی می‌ماند. مسیر محصول RIFT، ICD گرافیکی و Backend سخت‌افزاری GPU است. در این نسخه هیچ Backend برای NPU تعریف یا ارائه نمی‌کنیم، چون میزبان‌های مقصد رابط مصرف‌پذیر آن را تأیید نکرده‌اند.


## خروجی محصول و قرارداد میزبان

خروجی نهایی RIFT یک **Vulkan ICD کامل** است، نه صرفاً Vulkan Layer و نه APK آزمایشگاهی.

- Peanuts Native: ZIP اندروید ARM64/Bionic با meta.json در ریشه و کتابخانه‌ای که libraryName دقیقاً به آن اشاره کند؛ پذیرش نهایی با Readiness Check و Graphics self-test همان میزبان سنجیده می‌شود.
- DroidDeck: دو Build مستقل Android/Bionic و Linux ARM64/glibc به‌همراه WSI مناسب هرکدام، metadata و manifest.json. کتابخانهٔ Android به‌تنهایی خروجی قابل‌تحویل DroidDeck نیست.
- GameHub: تا وقتی مسیر بارگذاری در نسخهٔ دقیق میزبان واقعاً آزمایش نشده، هیچ ZIP یا کتابخانه‌ای را سازگار با GameHub اعلام نمی‌کنیم.
- APK پروب فقط ابزار QA داخلی است و درایور قابل‌نصب برای این میزبان‌ها محسوب نمی‌شود.

در حال حاضر NPU/QNN در دامنهٔ محصول نیست؛ Backend آن را نمی‌سازیم تا یک میزبان هدف API واقعی و قابل‌مصرف برایش ارائه کند. ترجمهٔ دستورهای CPU بازی نیز به FEX/Box64/Cross86 یا مسیر بومی میزبان واگذار می‌شود.

 
## اولین درایور قابل‌بارگذاری Android

مسیر اولیهٔ محصول یک ICD واسط Vulkan برای Android ARM64 است: کتابخانهٔ `libvulkan_rift.so`، وابستگی دقیق `libc++_shared.so` و `meta.json` در ZIP استاندارد AdrenoTools. این ICD عملیات Vulkan را به درایور Qualcomm موجود واگذار می‌کند و در اولین بهینه‌سازی فقط Bind متوالی و کاملاً تکراری همان Pipeline را در همان Command Buffer حذف می‌کند. این خروجی درایور native مستقلِ تولیدکنندهٔ کد ماشین Adreno نیست؛ مسیر بارگذاری و اجرای آن باید روی OnePlus 15 و با Readiness/Graphics self-test در Peanuts Native اثبات شود.
