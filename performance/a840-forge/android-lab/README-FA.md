# A840 FORGE Android Vulkan Lab

این برنامه یک ابزار محلی Android/Vulkan برای اجرای کنترل‌شدهٔ چهار کرنل SPIR-V است:

- affine integer recurrence برای strength reduction و unroll
- شاخهٔ واگرا و عملیات صحیح
- دسترسی strided به SSBO در سه stride
- reduction با حافظهٔ workgroup و barrier

## ساخت و اجرا

workflow با نام A840 Shader Laboratory ابتدا Rust-GPU را کامپایل و ماژول‌های SPIR-V را اعتبارسنجی می‌کند، سپس entry pointها را با نام پایدار در assets قرار می‌دهد و APK اندروید را می‌سازد. artifact خروجی با نام A840-FORGE-Android-Vulkan-Lab در GitHub Actions در دسترس خواهد بود.

نسخهٔ ۰٫۲٫۲ فعلاً عمداً با پروفایل تشخیصی کم‌بار اجرا می‌شود: ۸۱۹۲ invocation، دو warm-up و ۱۲ نمونه برای هر Probe. این نسخه برای تشخیص کرش و تأیید مسیر Vulkan است، نه اعلام سود عملکرد نهایی. پس از عبور پایدار از همهٔ Probeها، پروفایل کامل با ۶۵۵۳۶ invocation و اندازه‌گیری طولانی‌تر دوباره فعال خواهد شد. زمان pipeline creation و CPU submit/wait جداگانه ثبت می‌شوند و خروجی هر شیدر با مرجع CPU کنترل می‌شود.

پیش از مراحل اصلی و پس از اولین dispatch، checkpoint در فایل a840-forge-report.json ذخیره می‌شود. اگر برنامه بسته شود، با باز کردن دوبارهٔ APK آخرین مرحلهٔ ثبت‌شده نمایش داده می‌شود؛ برای این تشخیص به لاگ‌گیری سیستمی یا Shizuku نیاز نیست. گزارش نهایی نیز از داخل برنامه قابل کپی یا اشتراک‌گذاری است.

## محدودیت انتساب درایور

این APK از Vulkan Loader و درایور پیش‌فرض قابل‌دسترسی به برنامهٔ Android استفاده می‌کند. درایوری که یک emulator به‌صورت اختصاصی برای process خودش بارگذاری می‌کند، لزوماً همان درایوری نیست که یک APK مستقل مشاهده می‌کند. به همین دلیل برنامه نام درایور گزارش‌شده توسط Vulkan را ثبت می‌کند و فیلد turnip_detected را فقط وقتی true می‌گذارد که نام درایور شامل Turnip باشد. در غیر این صورت نتایج فقط baseline درایور سیستم روی همان GPU هستند و نباید به patchهای Turnip نسبت داده شوند.

استاندارد Vulkan شناسهٔ KGSL چیپ A840 را در ویژگی‌های عمومی physical device ارائه نمی‌کند؛ بنابراین برنامه نام دستگاه، vendor/device ID، API version و driver properties را ثبت می‌کند و ادعای مشاهدهٔ شناسهٔ خصوصی چیپ نمی‌کند.

## زمان‌گیری و تفسیر

نسخهٔ پنجم گزارش، وضعیت حرارتی Android و منشأ دقیق بارگذاری درایور را ثبت می‌کند. تحلیل‌گر A/B اگر وضعیت حرارتی در طول یک Capture بیش از یک سطح جابه‌جا شود، آن اجرا را رد می‌کند تا throttling به‌عنوان سود یا زیان درایور اشتباه گرفته نشود.

برنامه همهٔ عنصرهای خروجی هر Dispatch را با مرجع CPU مقایسه می‌کند؛ تعداد مقایسه‌ها نیز در فیلد `correctness_checks` ثبت می‌شود و تحلیل‌گر A/B آن را با تعداد خروجی‌ها تطبیق می‌دهد.

GPU timestamp از query pool و timestampPeriod همان دستگاه به میلی‌ثانیه تبدیل می‌شود. برنامه علاوه بر timestampValidBits، ویژگی timestampComputeAndGraphics را هم بررسی می‌کند؛ queue یا دستگاه بدون پشتیبانی معتبر زمان‌گیری Compute رد می‌شود. زمان host submit/wait معیار زمان GPU نیست. این benchmarkهای محاسباتی نیز معادل FPS بازی یا تمام workloadهای گرافیکی نیستند.

برای مقایسهٔ نسخه‌های درایور، اجراها را در وضعیت حرارتی مشابه، با تنظیمات یکسان و به ترتیب متناوب انجام بده. در workloadهای strided، اندازهٔ بافر ورودی متناسب با stride است تا همهٔ invocationها دادهٔ معتبر بخوانند؛ تعداد عنصرها و اندازهٔ واقعی بافر ورودی/خروجی در هر Probe ثبت و هنگام A/B بررسی می‌شود. برای انتساب به Turnip باید هم baseline و هم candidate واقعاً Turnip باشند و نام/شناسهٔ خانوادهٔ درایور یکسان بماند.


## مقایسهٔ A/B روی گزارش‌های APK

سه اجرای baseline و سه اجرای candidate را در وضعیت حرارتی مشابه ذخیره کن. سپس اجرا کن:

    python3 performance/a840-forge/a840_android_ab.py evaluate \
      --baseline baseline-1.json --baseline baseline-2.json --baseline baseline-3.json \
      --candidate candidate-1.json --candidate candidate-2.json --candidate candidate-3.json \
      --candidate-id candidate-name --workload-id adreno840-lab \
      --output android-ab-result.json

این ابزار فقط گزارش‌هایی را می‌پذیرد که صحت محاسباتشان pass شده باشد، دستگاه و تنظیمات workload یکسان باشند و وضعیت حرارتی جفت‌ها نزدیک بماند. زمان ساخت Pipeline و زمان host submit/wait نیز جداگانه گزارش می‌شود، اما معیار پذیرش سود GPU فقط GPU timestamp است. اگر هر دو گروه از درایور غیر-Turnip استفاده کنند، نتیجه system-driver-only است؛ اگر فقط یک طرف Turnip باشد، mixed-driver-provenance و اگر نام/شناسهٔ خانوادهٔ درایور متفاوت باشد، driver-family-mismatch گزارش می‌شود. این نتایج به FORGE نسبت داده نمی‌شوند.


## بارگذاری واقعی Mesa Turnip داخل APK

نسخهٔ ۰٫۲٫۰ از AdrenoTools برای بارگذاری درایور سفارشی در فضای خصوصی برنامه استفاده می‌کند. ZIP خروجی بیلد A840 شامل `libvulkan_freedreno.so` و `meta.json` است. برنامه کتابخانه را از ZIP استخراج، SHA-256 آن را ثبت و ELF نوع AArch64 را اعتبارسنجی می‌کند. روت یا Shizuku لازم نیست.

در برنامه، `Import Mesa Turnip ZIP` را بزنید و ZIP خروجی Turnip را انتخاب کنید؛ سپس `Use imported Turnip` و `Run GPU tests` را اجرا کنید. برای درایور Qualcomm، `Use Qualcomm system driver` را انتخاب کنید. اگر بارگذاری یا تشخیص Turnip شکست بخورد، آزمون متوقف می‌شود و به درایور سیستم fallback نمی‌کند.

گزارش v5 فیلدهای `loader_source`، `requested_driver` و SHA-256 کتابخانه را ثبت می‌کند. `turnip_detected=true` فقط وقتی ثبت می‌شود که درایور سفارشی انتخاب شده و هویت Mesa Turnip از Vulkan Driver Properties تأیید شود. آزمون‌های فعلی Compute هستند و جایگزین A/B گرافیکی بازی نیستند.

AdrenoTools از upstream با commit ثابت `8fae8ce254dfc1344527e05301e43f37dea2df80` دریافت و submoduleها بازگشتی دریافت می‌شوند؛ مجوزها در assets برنامه قرار می‌گیرند.
