# طرح اعتبارسنجی و پایش RIFT

## دروازه‌های کیفیت
1. Build: NDK/Clang و CMake قفل‌شده؛ ساخت Host و ARM64.
2. Static checks: هشدارهای Clang به‌صورت خطا، clang-tidy در مرحلهٔ بعد.
3. Memory/UB: ASan و UBSan در Host؛ libFuzzer seeded برای validator و lowering.
4. IR semantics: تست واحد برای verifier، folding، DCE و موارد مرزی overflow؛ برای f32 حفظ signed-zero و عدم تغییر توالی عملیات.
5. CFG semantics: diamond، loop-carried phi، predecessor consistency، dominance، reachability و branch target/type validation.
5. Lowering correctness: تست fixtureهای u32/bool/f32 SPIR-V، evaluator مستقل و verifier روی خروجی RIFT؛ مقایسهٔ before/after optimizer روی ۱۰٬۰۰۰ ورودی f32.
6. Parser robustness: fuzz corpus شامل حداقل یک ماژول Vulkan compute معتبر با helper scalar؛ mutation روی ورودی معتبر و نامعتبر. Header ID bound پیش از validator محدود می‌شود و آزمون regression مقدار بزرگ را رد می‌کند.
7. Vulkan conformance: آزمون‌های Vulkan CTS به‌صورت تدریجی با گسترش Frontend؛ اجرای همهٔ CTS شرط نسخهٔ کامل است.
8. Device: تست روی OnePlus 15 واقعی؛ گزارش خودکار داخل اپ/درایور.
9. Performance: A/B در صحنهٔ یکسان، تکرار کافی، اندازه‌گیری پایداری حرارتی و صحت تصویر.

## داده‌هایی که Runtime نهایی ثبت خواهد کرد
- CPU: زمان Compile، Pipeline creation، command recording و submit.
- GPU: Timestamp Query با رعایت timestampValidBits و timestampPeriod صف.
- Cache: نرخ Hit/Miss برای Shader و Pipeline.
- Memory: تخصیص، resident bytes، lifetime، eviction و میزان استفاده از heapهای واقعی.
- Frame: p50/p95/p99 زمان فریم و نرخ فریم پایدار.
- Thermal: وضعیت حرارتی Android و اثر آن روی نتایج.

## ابزارها
- CI: CMake/Ninja، Android NDK، Clang warnings، CTest.
- Host tests: ASan/UBSan و ThreadSanitizer در job جداگانه.
- Fuzzing: libFuzzer با ASan/UBSan و corpus معتبر u32 و f32؛ هدف مجزای rift_spirv_fuzz کد parser/lowering خود RIFT را با coverage instrumentation می‌سازد، بدون تغییر کتابخانهٔ عادی.
- Runtime trace: ring buffer داخلی و خروجی JSON/Perfetto.
- ابزارهای اختیاری: Android Performance Analyzer، AGI و Snapdragon Profiler.

Perfetto و ابزارهای خارجی مکمل‌اند؛ مسیر پایهٔ تشخیص باید در خود RIFT باقی بماند و به Root، Shizuku یا استخراج دستی لاگ نیاز نداشته باشد.

## قاعدهٔ پذیرش عملکرد
تغییر فقط زمانی پذیرفته می‌شود که:
- از نظر معنایی و تصویری صحیح باشد؛
- هیچ آزمون پایداری یا Vulkan را خراب نکند؛
- در A/B روی همان دستگاه و شرایط یکسان بهبود تکرارپذیر نشان دهد؛
- بهبود p95/p99 یا زمان GPU را نیز بررسی کرده باشد، نه فقط FPS لحظه‌ای.

سرعت بیشتر یک Shader به‌تنهایی به معنی افزایش FPS کل بازی نیست.
