# گزارش اعتبارسنجی سخت‌افزار RIFT روی Adreno 840

**وضعیت:** اجرای مستقیم فرمان CP و نوشتن GPU در حافظه روی دستگاه تأیید شده است. اجرای native shader توسط RIFT هنوز تأیید نشده است.

## هویت دستگاه و کرنل

این گزارش از اجرای یک‌بارهٔ APK نسخهٔ 0.21.6 با schema برابر `rift-device-characterization-v1` به دست آمده است.

| مشخصه | مقدار |
|---|---|
| دستگاه | OnePlus 15، مدل CPH2745 |
| محصول / برد | CPH2745IN / canoe |
| SoC | Qualcomm SM8850 |
| سیستم‌عامل | Android 17، API 37 |
| ABI | arm64-v8a |
| کرنل | `6.12.69-android16-6-g5fd39602326e-ab16372235-4k` |
| شناسهٔ GPU | `0x44050a31` (Adreno 840) |
| GMEM | 18,874,368 bytes (18 MiB) |
| KGSL | driver 3.14، device 3.1 |
| Firmware | PFP 22085906، PM4 22085680 |
| آدرس UCHE GMEM | `0x4000000` |
| بالاترین bank bit | 16 |
| GPU address bitness | 48 |

داده‌های clock از مسیرهای sysfs قابل خواندن نبودند و به‌صورت unavailable گزارش شدند. وضعیت حرارتی Android برابر `none` و دمای باتری 41.1°C بود؛ این مقدار، دمای die یا فرکانس GPU نیست و از آن نمی‌توان throttling یا فرکانس لحظه‌ای را استنتاج کرد.

## ۱. اجرای مستقیم KGSL: تأییدشده

مسیر مستقیم KGSL در همین دستگاه مراحل زیر را با موفقیت گذراند:

1. بازکردن `/dev/kgsl-3d0` و خواندن مشخصات دستگاه.
2. ایجاد و حذف Context نوع Vulkan.
3. تخصیص بافر GPU متعلق به RIFT و map کردن آن در CPU.
4. موفقیت cache clean برای فرمان و cache sync لازم برای بافر خروجی.
5. ساخت و اعتبارسنجی stream هفت‌dword شامل دقیقاً سه packet:
   `CP_NOP`، `CP_MEM_WRITE`، `CP_WAIT_MEM_WRITES`.
6. پذیرش submission توسط KGSL با status و errno برابر صفر؛ Context نیز fault نشد.
7. موفقیت انتظار timestamp شمارهٔ 1.
8. invalidate کردن خروجی و خواندن مقدار `0xa840c0de`؛ مقدار مشاهده‌شده دقیقاً با sentinel مورد انتظار برابر بود.

**نتیجهٔ معتبر:** فرمان CP_MEM_WRITE واقعاً روی GPU اجرا شد و نوشتن GPU به حافظهٔ متعلق به RIFT با readback صحیح تأیید شد. صرف پذیرش draw object یا پایان timestamp برای این نتیجه کافی نبود؛ تطبیق sentinel شاهد تعیین‌کننده است.

**مرز نتیجه:** این stream شیدر نیست. هیچ native shader، draw، compute dispatch یا workload بازی در مسیر KGSL ارسال نشده است. بنابراین این آزمون هنوز backend شیدر مستقل RIFT یا افزایش FPS را اثبات نمی‌کند.

## ۲. مسیر Vulkan سیستم: شیدرهای تولیدشده توسط RIFT

سه مسیر Vulkan گزارش شدند. این اجراها از Android system/vendor Vulkan driver استفاده کردند؛ نه از ICD مستقل RIFT و نه از backend native KGSL.

### خط مبنای Vulkan

- Vulkan API گزارش‌شده: 1.4.295.
- Compute queue پیدا و Device/Pipeline ساخته شد.
- Dispatch و fence تکمیل شدند و مقدار `0xa840` با oracle تطبیق داشت.
- این بخش تنها خط مبنای صحت و زمان‌سنجی Vulkan سیستم است.

### شیدر زنجیرهٔ صحیح سریال

- RIFT یک زنجیرهٔ 192 عملیات صحیح 32 بیتی را به SPIR-V تبدیل کرد.
- ماژول خروجی 1,107 کلمهٔ 32 بیتی داشت.
- یک warm-up و 64 dispatch زمان‌گیری‌شده اجرا شدند.
- خروجی مشاهده‌شده `0x74e1d911` و برابر با مقدار مورد انتظار بود.
- median زمان GPU برای batch زمان‌گیری‌شده: 125,208 ns.
- آمار Pipeline Executable درایور: 1,036 دستور کل، 320 دستور ALU سی‌ودوبیتی، register footprint برابر 1، scratch برابر صفر و ALU fiber occupancy برابر 100%.

### شیدر ALU موازی و StorageBuffer

- 4,096 invocation؛ هر invocation یک عنصر ورودی و یک عنصر خروجی مستقل.
- ورودی و خروجی در دو StorageBuffer جدا قرار داشتند.
- هر invocation زنجیرهٔ 192 عملیات صحیح را اجرا کرد.
- یک warm-up و پنج نمونهٔ مستقل، هرکدام شامل 8 dispatch زمان‌گیری‌شده.
- هر 4,096 خروجی با CPU oracle تطبیق داشت.
- نمونه‌های GPU (ns): `[19843, 19947, 19635, 19635, 19583]`.
- median: **19,635 ns**؛ min: 19,583 ns؛ max: 19,947 ns.
- آمار Pipeline Executable: 1,041 دستور کل، 321 دستور ALU سی‌ودوبیتی، register footprint برابر 1، scratch برابر صفر و occupancy برابر 100%.

این زمان مربوط به batch هشت‌dispatchی و barrierهای داخلی آن است، نه latency یک دستور ALU. نرخ عملیات مشتق‌شده از تعداد عملیات IR نیز **throughput دستور ماشین native نیست**. آمار vendor compiler فقط برای همان شیدرها و همین درایور معتبر است.

## ۳. قابلیت‌های کشف‌شده، نه لزوماً اجراشده

- اندازهٔ subgroup برابر 64 بود و دستگاه اندازهٔ جایگزین دیگری گزارش نکرد.
- قابلیت packed 4x8-bit integer dot product در مشخصات Vulkan به‌عنوان accelerated گزارش شد.
- اما در این گزارش یک‌باره، feature مربوط به integer dot product فعال نشده و workload مربوط به `OpUDotKHR` اجرا نشده است؛ بنابراین این گزارش جدید benchmark UDOT نیست.
- Pipeline Executable Properties درایور فعال بود، اما `internal_representations` خالی و payload صادرشده صفر بایت بود. پس از این گزارش نمی‌توان disassembly یا باینری native شیدر را استخراج کرد.

## ۴. معنای نتیجه برای معماری RIFT

اکنون یک مرز مهم در مسیر مستقل RIFT پشت سر گذاشته شده است:

- KGSL device discovery، context lifecycle، allocation، mmap، cache ownership، submission، timestamp retirement و GPU-write readback روی دستگاه واقعی تأیید شده‌اند.
- تولید SPIR-V از IR و اجرای صحیح آن در Vulkan سیستم نیز تأیید شده است.
- اما مسیر فعلی این دو را به یک اجرای native متصل نمی‌کند: CP smoke test مستقیماً از KGSL استفاده می‌کند؛ شیدرهای RIFT هنوز توسط درایور Vulkan سیستم کامپایل و اجرا می‌شوند.

### گام‌های لازم پیش از اولین native compute روی KGSL

1. **اعتبارسنجی ISA:** کاندید Cat2 فعلی فقط bit-packing round-trip و مدل نرم‌افزاری دارد. encoding باید با golden vector قابل اتکا یا اجرای سخت‌افزاری کنترل‌شده روی همین نسل تأیید شود.
2. **Shader ABI:** قرارداد واقعی ورودی‌ها، رجیسترهای system value، مقداردهی پارامترها، بازگشت، خروجی و metadata برنامه باید تعریف شود.
3. **زمان‌بندی و hazard:** ترتیب SSA به‌تنهایی برای اجرای GPU کافی نیست. وابستگی‌های داده، latency واقعی دستورها، فاصله‌گذاری/scoreboard و کنترل منابع باید با دادهٔ معتبر A840 مدل شوند؛ latency نسل دیگر را نباید بدون اندازه‌گیری کپی کرد.
4. **Compute command setup:** stream کامل و معتبر برای راه‌اندازی compute، بارگذاری برنامه، descriptor/resourceها، dispatch و synchronization باید ساخته شود. CP smoke-test سه‌packetی جایگزین آن نیست.
5. **آزمون محدود سخت‌افزاری:** ابتدا یک kernel بسیار کوچک با خروجی sentinel و oracle CPU روی همین گوشی اجرا شود؛ تنها بعد از تطبیق کامل خروجی، دامنهٔ opcodeها و حافظه گسترش یابد.
6. **ICD و میزبان‌ها:** پس از تثبیت اجرای native، Vulkan ICD و مسیر بارگذاری واقعی در Peanuts Native، GameHub و DroidDeck باید جداگانه یکپارچه و اعتبارسنجی شوند.

تا پیش از عبور از این مراحل، Cat2 backend باید candidate-only باقی بماند و هیچ کاندید اثبات‌نشده‌ای نباید به‌عنوان shader اجرایی به KGSL ارسال شود.

## جمع‌بندی وضعیت

| قابلیت | وضعیت |
|---|---|
| KGSL مستقیم و دسترسی حافظه | تأییدشده روی دستگاه |
| اجرای CP_MEM_WRITE و readback | تأییدشده روی دستگاه |
| تولید SPIR-V از IR RIFT | تأییدشده |
| اجرای SPIR-V از مسیر Vulkan سیستم | تأییدشده |
| native A840 shader encoding | کاندید آفلاین؛ تأییدنشده |
| اجرای native compute از KGSL | انجام‌نشده |
| RIFT مستقل Vulkan ICD | انجام‌نشده |
| ادعای بهبود FPS بازی | هنوز داده‌ای وجود ندارد |
