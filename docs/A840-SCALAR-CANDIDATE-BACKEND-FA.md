# Backend کاندید ماشین A840 — زیرمجموعهٔ ALU اسکالر

این مرحله نخستین مسیر تولید کاندید کد ماشین از IR خود RIFT است؛ هنوز backend
کامل، shader کامل، یا binary قابل بارگذاری نیست.

## محدودهٔ دقیق

- ورودی: تابع SSA خالص و خطی با یک مقدار بازگشتی.
- نگاشت فعلی: `add.u`, `sub.u`, `and.b`, `or.b`, `xor.b`,
  `add.f`, `mul.f`.
- قالب: یک دستور Cat2 شصت‌وچهار بیتی با سه GPR اسکالر؛ full 32-bit
  operands، بدون source modifier، saturation، repeat، condition یا sync flag.
- تخصیص: linear-scan محافظه‌کارانه روی live intervalها؛ اگر GPR budget
  اعلام‌شده کافی نباشد، compiler fail-closed می‌کند؛ spill code وجود ندارد.
- target gate: شناسهٔ تراشه باید دقیقاً `0x44050A31` باشد. budget رجیستر
  باید صریحاً توسط فراخواننده داده شود و از `reg_size_vec4` حدس زده نمی‌شود.

## منبع شناخت قالب و مرز اعتبارسنجی

قالب عمومی IR3 در مرجع بازِ Freedreno به‌صورت 64-bit instruction و دسته‌بندی
Cat2 در high bits توصیف شده است؛ opcodeهای زیرمجموعه و فیلدهای Cat2 نیز در
همان مرجع مشخص‌اند:

- https://chromium.googlesource.com/chromiumos/third_party/mesa/+/a17edd5fe64daa46c3f2ed8f248d481c991a6c91/src/freedreno/isa/ir3.xml
- https://chromium.googlesource.com/chromiumos/third_party/mesa/+/433d87a572a15be1581679fc47d17faf3ac6b241/src/freedreno/isa/ir3-cat2.xml
- https://docs.mesa3d.org/isaspec.html

این‌ها مرجع عمومی encoding برای خانوادهٔ IR3 هستند، نه manual رسمی Qualcomm
یا بردارهای آزمون تأییدشدهٔ Adreno 840. خود سند encoding نیز TODO مربوط به
تفاوت‌های نسل‌های بعدی را ذکر می‌کند. بنابراین خروجی فعلی فقط **کاندید آفلاین**
است و هیچ کد آن به KGSL ارسال نمی‌شود. تست round-trip صحت داخلی bit packing را
می‌سنجد، نه صحت اجرای A840.

## آنچه هنوز وجود ندارد

shader ABI و مقداردهی ورودی‌های GPU، خروجی/return convention، کنترل جریان،
phi resolution، constant materialization، load/store، barrier lowering،
scheduler/hazard mitigation، spill، texture operations، descriptor binding،
program metadata و command-stream setup هنوز پشتیبانی نمی‌شوند. هیچ ادعای
FPS یا اجرای native shader از این مرحله نتیجه نمی‌شود.

گام بعدی: تثبیت encoding با بردارهای باینری واقعی از همان A840، سپس اضافه‌کردن
shader entry ABI و زمان‌بند مبتنی بر دادهٔ معتبر A840؛ تا آن زمان این مسیر
صرفاً آفلاین و fail-closed باقی می‌ماند.


## مسیر مستقیم SPIR-V به کاندید Cat2

رابط جدید compile_a840_scalar_alu_candidate_from_spirv تابع نام‌برده را با
scalar importer موجود lower می‌کند و تنها در صورت موفقیت، کاندید ALU را می‌سازد.
در نتیجه برای نمونهٔ محدود add/xor دیگر لازم نیست IR را دستی بسازیم.

این اتصال همچنان تابع تک-basic-block و بدون memory/control-flow است. خروجی فقط
بدنهٔ کاندید Cat2 است؛ نه prolog/epilog، نه descriptor ABI، نه shader کامل و
نه باینری قابل‌بارگذاری توسط GameHub یا Peanuts Native. opcode یا ورودی خارج از
زیرمجموعه به‌صورت fail-closed رد می‌شود.


## نگاشت ورودی‌های کاندید

نتیجهٔ کامپایل اکنون parameter_registers را به ترتیب پارامترهای IR برمی‌گرداند.
این فقط نگاشت ورودی‌های بدنهٔ ALU است؛ قرارداد فراخوانی GPU، بارگذاری uniform،
رجیسترهای system value یا shader prolog/epilog محسوب نمی‌شود.

تست جدید ۱۰٬۰۰۰ جفت ورودی را از روی کلمات Cat2 decode و در یک مدل scalar
اجرا می‌کند و نتیجهٔ add/xor را با oracle محاسباتی مقایسه می‌کند. این آزمون
خطاهای نگاشت SSA به رجیستر و ترتیب تولید کلمات را می‌گیرد، اما جای آزمون روی
سخت‌افزار Adreno 840 را نمی‌گیرد.
