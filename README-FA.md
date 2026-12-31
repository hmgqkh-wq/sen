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
- [x] دو مسیر مستقل SPIR-V lowering: مسیر خطی تک-basic-block و مسیر CFG برای branch/selection/loop/phi در scalar subset.
- [x] CFG verifier با reachability، dominance و بررسی edge-useهای phi؛ CFG DCE با حفظ signature و fail-atomic.
- [x] ساخت کتابخانه‌های استاتیک ARM64 برای Android از طریق NDK.
- [x] اپ امکان‌سنجی اولیهٔ بازکردن /dev/kgsl-3d0 ساخته شده است.
- [ ] lowering برای vector/pointer، memory effects، OpSwitch، function calls و control flowهای پیچیده‌تر؛ نیازمند گسترش semantics و IR.
- [ ] دسترسی واقعی ioctlهای KGSL و ارسال فرمان روی OnePlus 15؛ هنوز روی گوشی تأیید نشده است.
- [ ] Vulkan Frontend/ICD، command/resource/sync runtime و Backend اختصاصی A840؛ هنوز پیاده‌سازی نشده‌اند.

## ساختار

- include/rift و src: هستهٔ C++20 مستقل.
- include/rift/spirv و src/spirv: اعتبارسنجی، reflection و lowering محدود SPIR-V.
- app/kgsl-probe: اپ Android/ARM64 برای سنجش بازشدن پایه‌ای node دستگاه KGSL؛ بدون Vulkan Device و بدون GPU submission.
- tests/fuzz-corpus: چهار seed معتبر برای scalar integer، scalar binary32، CFG diamond و CFG loop؛ Fuzzer هم validator و هم lowering خطی/گرافی را صدا می‌زند.
- tests: تست‌های IR، optimizer، SPIR-V، lowering، SPSC و امکان‌سنجی پلتفرم.
- docs: معماری، محدودیت‌های Android و معیارهای پذیرش.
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

برای fuzzing با Clang، هدف مجزای rift_spirv_fuzz، خود کد parser/lowering را با پوشش libFuzzer می‌سازد و کتابخانهٔ عادی RIFT را تغییر نمی‌دهد. Corpus شامل یک ماژول compute معتبر و تابع scalar است تا ورودی‌های mutationشده وارد مسیر lowering شوند:

    cmake -S . -B build-fuzz -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DRIFT_BUILD_FUZZERS=ON
    cmake --build build-fuzz --target rift-fuzz-spirv
    ./build-fuzz/rift-fuzz-spirv tests/fuzz-corpus

## ساخت Android ARM64

    ANDROID_NDK_HOME=/path/to/android-ndk ./scripts/build-android.sh

اسکریپت کتابخانه‌های librift_core.a، librift_spirv.a و libSPIRV-Tools.a را به‌همراه headerهای عمومی RIFT در build-android/dist/ قرار می‌دهد. این آرشیوها کتابخانه‌های داخلی‌اند، نه یک Vulkan driver قابل‌نصب.

## SPIR-V frontend و lowering فعلی

تابع rift::spirv::validate_module ماژول را در محیط Vulkan 1.4 اعتبارسنجی می‌کند و header، capabilityها، entry pointها، interface IDها و workgroup size را گزارش می‌دهد.

تابع `rift::spirv::lower_scalar_function(words, name)` پس از اعتبارسنجی کامل ماژول، تابعی را با نام OpName یا OpEntryPoint پیدا می‌کند و زیرمجموعهٔ pure scalar را در یک basic block به `rift::ir::Function` تبدیل می‌کند. تابع `rift::spirv::lower_scalar_cfg_function(words, name)` همان subset scalar را به `GraphFunction` با branch، conditional branch، selection/loop merge، `OpPhi` و return terminatorها تبدیل می‌کند. هر دو مسیر IDهای SPIR-V را حفظ می‌کنند و verifier مربوط به IR را اجرا می‌کنند.

هر opcode خارج از subset پشتیبانی‌شده، OpSwitch، حافظه، pointer، vector، call و float غیر از binary32 scalar رد می‌شود و هیچ IR ناقصی برگردانده نمی‌شود. CFG فعلی تمام بلوک‌های تابع را reachable می‌خواهد. مقادیر f32 به‌صورت raw IEEE-754 binary32 نگه‌داری می‌شوند؛ optimization شناور فقط DCE است و folding/reassociation/contraction/CSE انجام نمی‌شود. CFG DCE فقط روی دستورهای pure فعلی اجرا می‌شود و به‌صورت edge-aware مصرف‌کننده‌های phi را دنبال می‌کند. برای جلوگیری از مصرف غیرعادی حافظه، ID bound هدر SPIR-V پیش از validator به سقف سیاستی ۱٬۰۴۸٬۵۷۶ محدود شده است. این هنوز shader compiler کامل یا GPU code generator نیست.

## معنای IR فعلی

IR تک‌تعریفی SSA است. `Function` برای یک basic block و `GraphFunction` برای چند basic block، edge و phi node استفاده می‌شود. محاسبات u32 با wrap پیمانه‌ای 2^32 تعریف شده‌اند. Booleanهای پارامتر در مرز تابع باید canonical و برابر صفر یا یک باشند. همهٔ opcodeهای فعلی pure هستند؛ Load/Store، atomic، barrier و اثرات حافظه هنوز مدل نشده‌اند. `eliminate_dead_values(GraphFunction&)` حذف کد مردهٔ گرافی را با دنبال‌کردن phi edgeها انجام می‌دهد؛ بهینه‌ساز خطی روی GraphFunction اجرا نمی‌شود.

## آزمون دسترسی KGSL روی گوشی

APK مربوط به RIFT KGSL Feasibility Probe فقط تلاش می‌کند /dev/kgsl-3d0 را با حالت read/write باز کند، نتیجه و errno را نمایش می‌دهد و گزارش JSON تولید می‌کند. هیچ ioctl گرافیکی، تخصیص حافظهٔ GPU، ساخت Vulkan Device یا اجرای فرمانی انجام نمی‌دهد. موفقیت آن فقط دسترسی فایل را ثابت می‌کند، نه امکان اجرای مستقل GPU.

## اصول پروژه

1. هیچ کد Mesa/Turnip به‌عنوان پایهٔ اجرایی RIFT وارد این شاخه نمی‌شود.
2. Vulkan و KGSL فقط از رابط‌های مستند و قابلیت‌های واقعاً کشف‌شدهٔ دستگاه استفاده می‌کنند.
3. بهینه‌سازی Shader باید معنا و صحت تعریف‌شده داشته باشد؛ تغییر تصویر یا حذف تقریبی کار ممنوع است.
4. ادعای عملکرد فقط با A/B روی همان دستگاه، همان صحنه، همان تنظیمات و شرایط حرارتی کنترل‌شده پذیرفته می‌شود.
5. ابزار تشخیص پایه باید داخل خود RIFT باشد و به Root، Shizuku یا استخراج دستی لاگ نیاز نداشته باشد.
6. RIFT تا زمان پیاده‌سازی ICD و عبور از آزمون‌های سازگاری، درایور Vulkan کامل معرفی نمی‌شود.

## دستگاه هدف

پروفایل توسعه: OnePlus 15، Android 17، ABI نوع arm64-v8a و Adreno 840 با شناسهٔ گزارش‌شدهٔ 0xffff44050A31. این مقادیر هدف توسعه‌اند و به‌تنهایی دسترسی سخت‌افزاری را ثابت نمی‌کنند.
