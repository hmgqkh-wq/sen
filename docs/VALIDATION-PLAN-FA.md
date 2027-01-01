# طرح اعتبارسنجی و پایش RIFT

## دروازه‌های کیفیت
1. Build: NDK/Clang و CMake قفل‌شده؛ ساخت Host و ARM64.
2. Static checks: هشدارهای Clang به‌صورت خطا، clang-tidy در مرحلهٔ بعد.
3. Memory/UB: ASan و UBSan در Host؛ libFuzzer seeded برای validator و lowering.
4. IR semantics: تست واحد برای verifier، folding، linear DCE و موارد مرزی overflow؛ برای f32 حفظ signed-zero و عدم تغییر توالی عملیات.
5. CFG semantics: diamond، loop-carried phi، switch/default/case edges، deduplication یال‌های مشترک، predecessor consistency، dominance، reachability و branch target/type validation.
6. CFG optimizer: edge-aware DCE با حفظ phi inputs و function signature، verifier قبل/بعد، و آزمون atomic rollback در ورودی نامعتبر.
7. Lowering correctness: fixtureهای u32/bool/f32 و SPIR-V CFG با OpSwitch؛ evaluator مستقل برای اجرای diamond/loop/switch قبل و بعد از CFG optimizer.
8. Round-trip correctness: `GraphFunction → SPIR-V → SPIRV-Tools Validator → GraphFunction` برای diamond، loop، switch و scalar f32؛ خروجی قبل و بعد از emit باید در evaluator همان نتیجه را بدهد.
9. Parser robustness: fuzz corpus پنج‌گانهٔ Vulkan scalar u32/f32 و CFG diamond/loop/switch؛ mutation روی validator، lowering خطی/گرافی، CFG optimizer و emitter. Header ID bound پیش از validator محدود می‌شود.
10. Vulkan conformance: آزمون‌های Vulkan CTS به‌صورت تدریجی با گسترش Frontend؛ اجرای همهٔ CTS شرط نسخهٔ کامل است.
11. Device: تست روی OnePlus 15 واقعی؛ گزارش خودکار داخل اپ/درایور.
12. Performance: A/B در صحنهٔ یکسان، تکرار کافی، اندازه‌گیری پایداری حرارتی و صحت تصویر.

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
- Fuzzing: libFuzzer با ASan/UBSan و corpus معتبر u32، f32، CFG diamond، loop و switch؛ target مجزا validator، lowering خطی/گرافی، optimize_cfg و emitter را با coverage instrumentation می‌سازد.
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


## GPU timing baseline (probe v0.5)

The Vulkan compute probe performs one warm-up dispatch and then a bounded batch of 64 fixed dispatches. If the selected compute queue reports nonzero timestampValidBits and timestampComputeAndGraphics, a two-entry Vulkan timestamp query is used around the batch. The delta is masked to the queue's valid timestamp width and converted using timestampPeriod. If timestamp queries are unavailable, the compute/readback validation still runs and the report states that timing is unavailable. This batch is a dispatch-overhead baseline only, not an ALU-throughput or bandwidth benchmark. A successful run must verify the fixed readback, complete its fence, and clean up all resources.
