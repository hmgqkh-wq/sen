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


## اصلاح encoder Cat2 با golden vector مستقل A8XX Gen8

بازبینی عمیق‌تر نشان داد نسخهٔ قبلی encoder فقط word format را از round-trip
داخلی عبور می‌داد و دو فیلد ضروری GPR source را تنظیم نمی‌کرد. نسخهٔ جدید:
- `SRC1_R` و `SRC2_R` را برای هر دو منبع GPR فعال می‌کند.
- `FULL=1` را برای operandهای ۳۲بیتی نگه می‌دارد.
- دو فیلد ۱۶بیتی multisrc را با رجیستر GPR در bits 0..7 و `LAST` در bit 10
  مدل می‌کند؛ modifier، constant، relative و half-source همچنان رد می‌شوند.
- `LAST` را از live interval هر ورودی محاسبه می‌کند و تنها در آخرین مصرف همان
  مقدار قرار می‌دهد.
- decoder اکنون نبودن هرکدام از فیلدهای register-mode یا presence فیلدهای
  modifier/encodingهای خارج از زیرمجموعه را fail-closed رد می‌کند.

Golden vector تازه:
`add.u r0.x, r48.x, (last)r0.x` → `0x42181800040000c0`.
این word در capture واقعی Adreno 830 از خانوادهٔ A8XX Gen8 ثبت شده و با قالب
Cat2 در metadata عمومی IR3 سازگار است. این یک تأیید مستقل از round-trip داخلی
است، ولی **مدرک اجرای Adreno 840 نیست**؛ backend همچنان candidate-only است و
هیچ word از این encoder به KGSL ارسال نمی‌شود.

مراجع دادهٔ encoding و golden vector:
- https://github.com/marchaesen/vcxsrv/blob/d0a1eaf7ee15fcdf4f683388a88fec49078e6408/mesalib/src/freedreno/isa/ir3-cat2.xml
- https://github.com/scarletnx/xspe/blob/fdff32904459b60b08aa5b5bdfcd2a3731e0fcaa/tests/isa/adreno/compute.lisp


## همگام‌سازی shared register و محدودهٔ allocator

بردار golden مربوط به A830 علاوه بر دو بیت GPR-source و `LAST`، بیت
`SS` (bit 44) را نیز دارد؛ این دستور از `r48.x`، فضای shared register
workgroup، می‌خواند. API encoder اکنون `sync` را صریحاً مدل می‌کند و decoder
آن را می‌خواند؛ modifierهای دیگر همچنان fail-closed رد می‌شوند.

برای مسیر عمومی scalar candidate، allocator فقط ۱۹۲ مؤلفهٔ scalar نخست را
می‌پذیرد و به پنجرهٔ shared registerها و رجیسترهای special وارد نمی‌شود.
دسترسی به shared/system values بعداً باید با shader ABI و synchronization
مستقل تعریف شود؛ این compiler کاندید نباید آن‌ها را به‌عنوان GPR آزاد تخصیص دهد.
بردار A830 با `SS=1` صرفاً golden encoding است، نه مجوز استفاده از shared
register در ABI فعلی RIFT.
