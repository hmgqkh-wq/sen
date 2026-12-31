# RIFT A840

**Render-Intent Fusion & Temporal Execution — موتور مستقل گرافیکی برای Adreno 840**

RIFT با هدف ساخت یک پیاده‌سازی مستقل Vulkan برای Adreno 840 آغاز شده است؛ نه یک شاخه یا بازبسته‌بندی دیگر از Mesa/Turnip. این شاخه سورس اجرایی Mesa/Turnip را به‌عنوان پایه استفاده نمی‌کند. RIFT هنوز درایور Vulkan کامل نیست و نباید به‌عنوان جایگزین Turnip نصب شود.

## وضعیت فعلی

- [x] شاخهٔ مستقل با درخت فایل پاک از A8xx ایجاد شد.
- [x] هستهٔ IR از نوع SSA با نوع‌های u32 و bool و پارامترهای تابع اضافه شد.
- [x] Verifier نوعی و بهینه‌ساز scalar شامل constant folding، algebraic simplification، CSE و DCE اضافه شد.
- [x] آزمون‌های تفاضلی با ۲۰٬۰۰۰ ورودی تصادفی و seed ثابت برای بررسی هم‌ارزی scalar optimizer اضافه شدند.
- [x] صف رخداد SPSC کم‌هزینه و آزمون هم‌زمانی اضافه شد.
- [x] SPIRV-Tools و SPIRV-Headers با commitهای دقیق برای Host و Android اضافه شدند.
- [x] اولین SPIR-V frontend stage: اعتبارسنجی ماژول با قواعد Vulkan 1.4، استخراج version و ID bound و شمارش دستورها.
- [ ] تبدیل دستورهای SPIR-V به RIFT SSA؛ هنوز پیاده‌سازی نشده است.
- [x] CI میزبان با Clang و ASan/UBSan؛ اجرای commit اولیهٔ SPIR-V هنوز در حال تأیید است.
- [ ] ساخت و بسته‌بندی کتابخانهٔ SPIR-V برای ARM64؛ پس از تکمیل CI تأیید می‌شود.
- [x] اپ امکان‌سنجی اولیهٔ دسترسی فرایند عادی Android به /dev/kgsl-3d0 ساخته شده است.
- [ ] دسترسی واقعی اپلیکیشن به KGSL روی OnePlus 15؛ هنوز روی گوشی تأیید نشده است.
- [ ] ساخت Context، تخصیص حافظه و ارسال فرمان GPU از طریق KGSL؛ هنوز انجام نشده است.
- [ ] Vulkan Frontend/ICD، command/resource/sync runtime و Backend اختصاصی A840؛ هنوز پیاده‌سازی نشده‌اند.

## ساختار

- include/rift و src: هستهٔ C++20 مستقل.
- include/rift/spirv و src/spirv: ورودی SPIR-V و گزارش اعتبارسنجی.
- app/kgsl-probe: اپ Android/ARM64 برای سنجش دسترسی پایه به node دستگاه KGSL؛ بدون Vulkan Device و بدون GPU submission.
- tests: تست‌های IR، optimizer، SPIR-V، SPSC و امکان‌سنجی پلتفرم.
- docs: معماری، محدودیت‌های Android و معیارهای پذیرش.
- .github/workflows/rift-ci.yml: ساخت و آزمون Host و ARM64 در GitHub Actions.

## وابستگی‌های SPIR-V

نسخه‌های upstream در CMake با SHA کامل قفل شده‌اند:
- KhronosGroup/SPIRV-Headers: ce4f29cd5a7b810166292fcf2bb0f7fb9918c60e
- KhronosGroup/SPIRV-Tools: 4276f839c27e956aa71fe0e509b149070c3bfcfa

این وابستگی فقط parser/validator و API رسمی SPIR-V را فراهم می‌کند. IR و optimizer اختصاصی RIFT باقی می‌مانند؛ هیچ کد Mesa/Turnip وارد RIFT نشده است.

## ساخت محلی هسته

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure
    ./build/rift-inspect

برای Cross-Compile کتابخانه‌های ARM64 با Android NDK:

    ANDROID_NDK_HOME=/path/to/android-ndk ./scripts/build-android.sh

اسکریپت، کتابخانه‌های librift_core.a، librift_spirv.a و libSPIRV-Tools.a را به‌همراه headerهای عمومی RIFT در build-android/dist/ قرار می‌دهد.

## SPIR-V frontend فعلی

تابع rift::spirv::validate_module یک word stream را در محیط Vulkan 1.4 اعتبارسنجی می‌کند. در صورت معتبر بودن، header و تعداد instructionها را گزارش می‌دهد. ورودی خالی، header نامعتبر و ماژول‌هایی که قواعد SPIR-V/Vulkan را نقض کنند رد می‌شوند و diagnostic نگه‌داری می‌شود.

این مرحله هنوز opcodeها را به IR مستقل RIFT پایین نمی‌آورد و بهینه‌سازی Shader انجام نمی‌دهد. مرحلهٔ بعد باید یک subset کوچک و دقیق از SPIR-V را به IR تایپ‌شده تبدیل کند و برای موارد پشتیبانی‌نشده صریحاً خطا بدهد؛ هیچ دستور ناشناخته‌ای نباید بی‌صدا حذف شود.

## معنای IR فعلی

IR تک‌تعریفی SSA است. هر مقدار نوع u32 یا bool دارد. Booleanها در مرز ورودی تابع باید به‌صورت canonical و برابر صفر یا یک باشند. محاسبات u32 با wrap پیمانه‌ای 2^32 تعریف می‌شوند.

تمام Opcodeهای فعلی pure هستند. Load/Store، atomic، barrier، subgroup، کنترل جریان و floating-point هنوز در IR وجود ندارند. این محدودیت عمدی است: تا زمانی که مدل حافظه، alias و ترتیب side effectها تعریف نشده، اضافه‌کردن چنین دستورهایی می‌تواند DCE یا CSE را از نظر معنایی ناامن کند.

## آزمون دسترسی KGSL روی گوشی

APK مربوط به RIFT KGSL Feasibility Probe فقط تلاش می‌کند /dev/kgsl-3d0 را با حالت read/write باز کند، نتیجه و errno را نمایش می‌دهد و گزارش JSON قابل اشتراک تولید می‌کند. هیچ ioctl گرافیکی، تخصیص حافظهٔ GPU، ساخت Vulkan Device یا اجرای فرمانی انجام نمی‌دهد.

موفقیت این آزمون فقط دسترسی فایل را ثابت می‌کند؛ نه مجاز بودن ioctlها و نه امکان اجرای مستقل GPU. شکست آن نیز مسیر Vulkan Driver سفارشیِ بارگذاری‌شده از طرف لانچر را به‌تنهایی رد نمی‌کند.

## اصول پروژه

1. هیچ کد Mesa/Turnip به‌عنوان پایهٔ اجرایی RIFT وارد این شاخه نمی‌شود.
2. Vulkan و KGSL فقط از رابط‌های مستند و قابلیت‌های واقعاً کشف‌شدهٔ دستگاه استفاده می‌کنند.
3. بهینه‌سازی Shader باید معنا و صحت تعریف‌شده داشته باشد؛ تغییر تصویر یا حذف تقریبی کار ممنوع است.
4. ادعای عملکرد فقط با A/B روی همان دستگاه، همان صحنه، همان تنظیمات و شرایط حرارتی کنترل‌شده پذیرفته می‌شود.
5. هیچ تستی نباید به Root، Shizuku یا استخراج دستی لاگ سیستم نیاز داشته باشد.
6. RIFT تا زمان عبور از آزمون‌های سازگاری، درایور Vulkan کامل معرفی نمی‌شود.

## دستگاه هدف

پروفایل توسعهٔ فعلی: OnePlus 15، Android 17، ABI نوع arm64-v8a و Adreno 840 با شناسهٔ گزارش‌شدهٔ 0xffff44050A31. این مقادیر هدف آزمون‌اند؛ اپ probe شناسهٔ GPU را جعل یا صرفاً از روی نام دستگاه استنتاج نمی‌کند.
