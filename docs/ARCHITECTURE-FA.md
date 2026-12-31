# معماری RIFT

## اصل طراحی
RIFT پیاده‌سازی مستقل و مرحله‌ای مسیر اجرای گرافیکی است:
1. Vulkan Frontend: اعتبارسنجی Vulkan، Instance/Device و dispatch.
2. RIFT IR و Compiler: ورود SPIR-V، تبدیل به SSA مستقل و بهینه‌سازی‌های اثبات‌پذیر.
3. Execution Graph: وابستگی منابع، همگام‌سازی و عمر اشیا.
4. A840 Hardware Backend: حافظه، صف‌ها، command submission و قابلیت‌های اختیاری Tile/HPM.
5. Android Host Integration: بسته‌بندی لانچر، بارگذاری و Telemetry.

## زبان‌ها
- C++20 و Android NDK/Clang: هستهٔ Driver، Runtime، IR، مدیریت منابع و KGSL.
- C-compatible ABI: مرز بارگذاری و UAPI.
- Rust: ابزارهای آفلاین، اعتبارسنج بسته‌ها، تحلیل گزارش و تست‌های کمکی.
- Slang: فقط برای Shader/Kernelهایی که خود RIFT می‌نویسد و به SPIR-V کامپایل می‌شوند.
- SPIRV-Tools: Parser/Validator و ابزار پایه؛ بهینه‌سازی اختصاصی در RIFT می‌ماند.

## IR و semantics فعلی
IR از نوع SSA با نوع‌های u32 و bool است. عملیات فعلی: پارامتر و ثابت، جمع/تفریق/ضرب، AND/OR/XOR، مقایسهٔ برابری و کمتر بودن unsigned، منطق Boolean و select.

مقادیر bool باید در مرز پارامتر صفر یا یک باشند. عملیات u32 با wrap پیمانه‌ای 2^32 تعریف می‌شوند. بهینه‌ساز شامل constant folding، algebraic simplification، CSE و DCE است. CSE عملوندهای جابه‌جاپذیر را canonical می‌کند.

آزمون تفاضلی، خروجی تابع قبل و بعد از بهینه‌سازی را برای ورودی‌های متعدد با seed ثابت مقایسه می‌کند. Verifier استفاده قبل از تعریف، تعریف تکراری، نوع operand نادرست، پارامتر ناسازگار و ثابت bool غیر canonical را رد می‌کند.

**محدودیت عمدی:** همهٔ Opcodeهای فعلی pure هستند. Load/Store، atomic، barrier، subgroup، کنترل جریان و float هنوز وجود ندارند. قبل از افزودن side effect باید مدل alias، ordering و effect وارد IR شود؛ وگرنه CSE/DCE می‌تواند معنای برنامه را خراب کند.

## مسیر سخت‌افزار
KGSL یک Backend هدف است، نه فرض قطعی. Probe فعلی فقط بازکردن node را بررسی می‌کند. پس از اثبات دسترسی، باید UAPI دقیق کرنل، memory mappings، context creation، synchronization و submission با تست‌های کوچک و قابل بازگشت بررسی شوند. تا آن زمان هیچ ioctl یا command stream ارسال نمی‌شود.

## حافظه Tile/HPM
قابل تخصیص بودن حافظهٔ داخلی باید از خود Runtime/Driver کشف شود. ظرفیت، alignment، extension و محدودهٔ اعتبار داده به‌صورت ثابت فرض نمی‌شود.

## استقلال از Mesa
کد RIFT به Mesa/Turnip لینک نمی‌شود و از سورس یا پچ آن کپی نشده است. مشخصات عمومی Vulkan، Android و KGSL مبنای پیاده‌سازی مستقل هستند.
