# RIFT A840

**Render-Intent Fusion & Temporal Execution — موتور مستقل گرافیکی برای Adreno 840**

RIFT با هدف ساخت یک پیاده‌سازی مستقل Vulkan برای Adreno 840 آغاز شده است؛ نه یک شاخه یا بازبسته‌بندی دیگر از Mesa/Turnip. این شاخه سورس اجرایی Mesa/Turnip را به‌عنوان پایه استفاده نمی‌کند. در این مرحله هنوز درایور Vulkan نیست و نباید به‌عنوان جایگزین Turnip نصب شود.

## وضعیت فعلی

- [x] شاخهٔ مستقل با درخت فایل پاک از A8xx ایجاد شد.
- [x] هستهٔ IR از نوع SSA با نوع‌های u32 و bool و پارامترهای تابع اضافه شد.
- [x] Verifier نوعی برای بررسی تعریف SSA، ترتیب استفاده، نوع operandها، امضای پارامترها و ثابت‌های Boolean اضافه شد.
- [x] بهینه‌ساز شامل constant folding، algebraic simplification، common-subexpression elimination و dead-code elimination است.
- [x] عملیات جمع، تفریق، ضرب، bitwise، مقایسهٔ unsigned، منطق Boolean و select پشتیبانی می‌شوند.
- [x] آزمون تفاضلی با ورودی‌های تصادفی و seed ثابت برای بررسی هم‌ارزی خروجی پیش و پس از بهینه‌سازی اضافه شد.
- [x] CI میزبان با Clang، ASan و UBSan در Commit 2a5273e موفق شد؛ آزمون CTest بدون خطا گذشت.
- [x] صف رخداد SPSC کم‌هزینه و آزمون هم‌زمانی اضافه شد.
- [x] امکان‌سنجی اولیهٔ دسترسی فرایند عادی Android به /dev/kgsl-3d0 و اپ ARM64 مربوط اضافه شد.
- [ ] دسترسی واقعی اپلیکیشن به KGSL روی OnePlus 15؛ هنوز روی گوشی تأیید نشده است.
- [ ] ایجاد Context، تخصیص حافظه و ارسال فرمان GPU از طریق KGSL؛ هنوز انجام نشده است.
- [ ] SPIR-V frontend، کامپایلر Shader، Vulkan Frontend/ICD و Backend اختصاصی A840؛ هنوز پیاده‌سازی نشده‌اند.

## ساختار

- include/rift و src: هستهٔ C++20 مستقل.
- app/kgsl-probe: اپ Android/ARM64 برای سنجش دسترسی پایه به node دستگاه KGSL؛ بدون Vulkan Device و بدون GPU submission.
- tests: تست‌های IR، بهینه‌ساز، SPSC و امکان‌سنجی پلتفرم.
- docs: معماری، محدودیت‌های Android و معیارهای پذیرش.
- .github/workflows/rift-ci.yml: ساخت و آزمون میزبان و APK در GitHub Actions.

## ساخت محلی هسته

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure
    ./build/rift-inspect

برای Cross-Compile کتابخانهٔ ARM64 با Android NDK:

    ANDROID_NDK_HOME=/path/to/android-ndk ./scripts/build-android.sh

## معنای IR فعلی

IR تک‌تعریفی SSA است. هر مقدار نوع u32 یا bool دارد. Booleanها در مرز ورودی تابع باید به‌صورت canonical و برابر صفر یا یک باشند. محاسبات u32 با wrap پیمانه‌ای 2^32 تعریف می‌شوند.

تمام Opcodeهای فعلی pure هستند. Load/Store، atomic، barrier، subgroup، کنترل جریان و floating-point هنوز در IR وجود ندارند. این محدودیت عمدی است: تا زمانی که مدل حافظه، alias و ترتیب side effectها تعریف نشده، اضافه‌کردن چنین دستورهایی می‌تواند DCE یا CSE را از نظر معنایی ناامن کند.

## آزمون دسترسی KGSL روی گوشی

از GitHub Actions، APK مربوط به RIFT KGSL Feasibility Probe را دریافت و نصب کن. برنامه فقط تلاش می‌کند /dev/kgsl-3d0 را با حالت read/write باز کند، نتیجه و errno را نمایش می‌دهد و گزارش JSON قابل اشتراک تولید می‌کند. هیچ ioctl گرافیکی، تخصیص حافظهٔ GPU، ساخت Vulkan Device یا اجرای فرمانی انجام نمی‌دهد.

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
