# A840 FORGE — مرحلهٔ اول و سخت‌سازی مسیر Build

این شاخهٔ آزمایشی فقط برای **Adreno 840 با شناسهٔ KGSL برابر `0xffff44050A31`** نوشته شده است. این ابزار هیچ سیاست سخت‌افزاری را به A810، A812، A825، A829، A830 یا A850 تعمیم نمی‌دهد.

## اجزای فعلی

- `audit_a840.py`: پروفایل واقعی A840 را از درخت Mesa می‌خواند، GMEM/CCU/Slice/Wave را کنترل می‌کند و دو بخش لازم برای Opt-in آزمایشی Concurrent Binning را در scope درست C++ ممیزی می‌کند.
- `fix_concurrent_binning.py`: اصلاح idempotent و fail-closed درون `tu_CreateDevice()`؛ تنها از `physical_device` و `physical_device->instance` استفاده می‌کند و اگر الگوی منبع دقیق نباشد، تغییر را رد می‌کند.
- `forge.py genome`: Trace نرمال‌شده با Schema نسخه‌دار را تحلیل می‌کند و Workload Genome می‌سازد. ورودی باید شناسهٔ دقیق A840 داشته باشد.
- `examples/a840-forge-trace.sample.json`: دادهٔ ساختگی برای آزمون Parser است؛ **از گوشی ضبط نشده و بنچمارک نیست**.

## اجرای ممیزی

پس از استخراج Mesa و اعمال Patch انتخابی:

```bash
python3 performance/a840-forge/audit_a840.py --mesa-dir turnip_workdir/mesa
```

برای `gen8-universal-plus` ممیزی سخت‌گیرانهٔ هر دو بخش Concurrent Binning اجرا می‌شود:

```bash
python3 performance/a840-forge/audit_a840.py \
  --mesa-dir turnip_workdir/mesa --require-a840-optin
```

خروجی JSON است. کد خروجی `2` یعنی وضعیت ممیزی `blocked` است. Variantهایی که Opt-in اختصاصی ندارند، می‌توانند با سیاست محافظه‌کارانهٔ upstream (Concurrent Binning خاموش) عبور کنند؛ این رفتار با Opt-in ناقص اشتباه گرفته نمی‌شود.

## اتصال به Build و اصلاح Concurrent Binning

در `gen8-universal-plus` دو بخش باید هم‌زمان صحیح باشند:

1. در `tu_CreateDevice()`، فقط دستگاه دقیق A840 با KGSL و متغیر محیطی `TU_A840_CONCURRENT_BINNING=1` از Force-disable عبور کند.
2. در `tu_physical_device_init()`، همان شرط A840/KGSL اجازه دهد `instance->drirc.perf.allow_concurrent_binning` فعال شود.

ممیز جدید هر دو محل و scope آن‌ها را جداگانه بررسی می‌کند. صرف وجود نام متغیر محیطی یا یک رشتهٔ مشابه در فایل برای عبور کافی نیست. Variantهای دیگر به مسیر محافظه‌کارانهٔ upstream وفادار می‌مانند.

فایل `patches/common/apply_common.sh` فقط در مسیر امن A840 این ممیزی را اجرا می‌کند. مسیر Legacy بدون تغییر به `apply_common_legacy.sh` واگذار می‌شود. فعال‌کردن Concurrent Binning سود عملکردی را تضمین نمی‌کند؛ این فقط یک مسیر آزمایشی قابل‌کنترل است.

## Workload Genome Schema

`genome` ورودی `a840-forge-trace-v1` می‌گیرد. ساختار نمونه در `examples/` است. زمان‌های GPU فقط از فیلدهای زمان‌گیری‌شدهٔ ورودی پذیرفته می‌شوند. نسبت دستورها و پرچم‌های Shader صرفاً **شاخص تحقیق** هستند و گلوگاه اندازه‌گیری‌شده محسوب نمی‌شوند.

```bash
python3 performance/a840-forge/forge.py genome \
  --input examples/a840-forge-trace.sample.json \
  --output genome.json
```

## گام بعدی پروژه

Collector کم‌هزینهٔ درون Turnip اکنون به‌صورت opt-in در apply_a840_telemetry.py وجود دارد: fingerprint هر Render Pass و Timestampهای GPU را با فعال‌سازی TU_A840_TELEMETRY=1 ثبت می‌کند. این ابزار هنوز shader-level counter یا runner مستقل Vulkan روی گوشی نیست و گزارش Render Pass را نباید با FPS کل بازی اشتباه گرفت. شکاف بعدی، اجرای SPIR-Vهای کنترل‌شده روی خود Adreno 840 و اتصال زمان GPU آنها به جست‌وجوی candidateهاست. هیچ ادعای FPS یا سود عملکردی بدون اندازه‌گیری واقعی ثبت نمی‌شود.


## بسته‌بندی دقیق بازه‌های GMEM برای A840

`apply_a840_gmem_packing.py` ابتدا طرح upstream و دو ترتیب قطعی (بزرگ‌ترین `cpp` اول و شروع زودتر طول عمر اول) را ارزیابی می‌کند. سپس برای Render Passهایی با حداکثر ۱۲ درخواست GMEM، یک حل‌گر دقیق برنامه‌ریزی پویا اجرا می‌کند: هر Slot می‌تواند به چند Attachment اختصاص یابد، به شرط آن‌که هیچ دو بازهٔ Subpass آن‌ها هم‌پوشانی نداشته باشد. هزینهٔ هر Slot برابر بیشترین `cpp` اعضای آن است و حل‌گر مجموع این هزینه‌ها را کمینه می‌کند. برای Render Passهای بزرگ‌تر، همان دو ترتیب قطعی حفظ می‌شوند.

این مرحله پس از کاندیدهای GMEM و فقط برای شناسهٔ دقیق `0xffff44050A31` اجرا می‌شود. برای استفاده از آن، یکی از ورودی‌های موجود `a840_gmem_maximize` یا `a840_gmem_lifetime_alias` باید روشن باشد. حالت exact در زمان ساخت Render Pass اجرا می‌شود؛ هیچ فرمان GPU یا Query جدیدی اضافه نمی‌کند. در صورت انتخاب طرح بهتر، پیام `[A840-FORGE][GMEM-EXACT]` هزینهٔ `cpp`، تعداد Slotها و Slotهایی را که ظرفیتشان به‌دلیل اختلاف `cpp` ارتقا یافته گزارش می‌کند.

کاهش مجموع `cpp` فقط کاهش ظرفیت رزروشدهٔ مدل GMEM است؛ معادل FPS یا GPU-time نیست و باید روی همان صحنه و همان تنظیمات، با و بدون کاندید مقایسه شود.


## SAGE — Sample-balanced Adaptive GMEM Engine

SAGE یک سیاست آزمایشی برای جایگزینی انتخاب احتمالاتی GMEM/SYSMEM در الگوریتم `profiled` است. فعال‌سازی فقط برای شناسهٔ دقیق Adreno 840 و با متغیر محیطی `TU_A840_POLICY=sage` انجام می‌شود؛ بدون این متغیر و روی GPUهای دیگر، مسیر upstream حفظ می‌شود.

- مرحلهٔ آموزش برای هر Render Pass با رزرو اتمیک CAS، انتخاب‌های GMEM و SYSMEM را متوازن می‌کند؛ این شمارنده انتخاب‌های صادرشده را ثبت می‌کند تا تأخیر تکمیل Timestampها باعث انباشته‌شدن انتخاب‌ها در یک مسیر نشود.
- پس از حداقل ۸ نمونهٔ GPU از هر مسیر، میانگین‌های زمان‌گیری‌شده برای انتخاب مسیر برنده به‌کار می‌روند.
- پس از آموزش، احتمال تصادفی ۵درصدی upstream کنار گذاشته می‌شود. مسیر برنده حفظ می‌شود و فقط وقتی مسیر دیگر حداقل ۲۰ میکروثانیه و حداقل ۵٪ بهتر باشد، ترجیح عوض می‌شود.
- برای جلوگیری از کهنه‌شدن تصمیم، مسیر رقیب به‌صورت counterfactual با فاصلهٔ تطبیقی ۴، ۸، ۱۶ یا ۳۲ تصمیم دوباره آزمایش می‌شود؛ فاصله با میزان اختلاف دو مسیر تنظیم می‌شود.
- SAGE فرمان GPU، Query یا Wait جدید اضافه نمی‌کند؛ از Timestampهای موجود استفاده می‌کند. پیام‌های `[A840-SAGE]` وضعیت فعال‌شدن، پایان آموزش و تغییر ترجیح را گزارش می‌کنند.

این یک کاندید الگوریتمی است، نه ادعای افزایش FPS. اثر آن باید در صحنهٔ ثابت، با تنظیمات یکسان و مقایسهٔ تکرارشوندهٔ baseline و SAGE اندازه‌گیری شود. متغیرهای قبلی تله‌متری و Autotune تغییر نمی‌کنند؛ فقط `TU_A840_POLICY=sage` به تنظیمات اجرای بازی اضافه می‌شود.


## انتخاب LDIB برای بارگذاری یکنواخت SSBO در A840

در کامپایلر IR3، بارگذاری‌های SSBO که از نظر NIR بین همهٔ invocationها آدرس یکسان دارند، در شرایط محدود می‌توانند به‌جای مسیر ISAM/Texture از callback معمول SSBO و دستور LDIB عبور کنند. این تبدیل فقط برای شناسهٔ دقیق Adreno 840 با شرط‌های هم‌زمان زیر اعمال می‌شود: آدرس non-divergent باشد، اندازهٔ داده ۳۲ بیت باشد و مقدار base در محدودهٔ فوری ۷‌بیتی LDIB یعنی کمتر از ۱۲۸ قرار بگیرد. تمام بارگذاری‌های دیگر مسیر upstream را حفظ می‌کنند.

این تغییر از یک آزمایش مستقل روی Adreno 840 الهام گرفته شده است که در آن دو گذر Gaussian Blur به‌ترتیب از ۲٫۵۷۲ به ۱٫۹۸۱ و از ۲٫۱۵۲ به ۱٫۹۲۳ میلی‌ثانیه رسیده‌اند. این اعداد نتیجهٔ آن محیط آزمایش‌اند، نه اندازه‌گیری OnePlus 15 یا تضمین افزایش FPS در بازی‌ها. پچ ما با guard اختصاصی A840 و آزمون idempotence/anchorهای مبهم نصب می‌شود.

## آزمون معنایی خودکار NIR

در مسیر `gen8-universal-plus`، پس از اعمال patchها و پیش از cross-build اندروید، یک build بومی میزبان از هدف `nir_tests` اجرا می‌شود. این تست‌ها خودِ پاس `nir_opt_if_store_forward` را روی IR واقعی NIR بررسی می‌کنند: forward شدن storeهای دو شاخه با آدرس‌های بازسازی‌شدهٔ هم‌ارز، رد کردن آدرس‌های دارای modifier متفاوت و رد کردن loadهای volatile.

مقایسهٔ آدرس‌ها fail-closed است: تفاوت modifierها و پرچم‌های معنایی ALU باعث رد تطبیق می‌شود و intrinsicهای غیرهمان SSA به‌صورت ساختاری حدس زده نمی‌شوند. این دروازه خطاهای معنایی کامپایلر را قبل از بسته‌بندی می‌گیرد؛ اجرای آن شبیه‌سازی Adreno 840 یا معیار FPS/توان عملیاتی GPU نیست.


## جلوگیری از predication روی دستورهای SFU در A840

در کامپایلر IR3، predication روی شاخه‌های برگ (leaf) می‌تواند حتی وقتی تمام invocationهای یک Wave شرط را رد می‌کنند، هزینهٔ دستورهای داخل شاخه را تحمیل کند. candidate جدید فقط روی شناسهٔ دقیق Adreno 840، اگر یکی از دو بلوک شاخه شامل یکی از دستورهای SFU شامل `rsq`، `sqrt`، `rcp`، `exp2`، `log2`، `sin` یا `cos` باشد، predication را رد می‌کند تا مسیر branch معمولی انتخاب شود. این قاعده فقط برای ifهایی بررسی می‌شود که هر شاخه دقیقاً یک بلوک دارد؛ دیگر GPUها و دیگر ifها مسیر اصلی Mesa را حفظ می‌کنند.

این candidate semantics شیدر را تغییر نمی‌دهد، فقط انتخاب کنترل‌جریان را عوض می‌کند. انگیزهٔ آن پژوهش منتشرشده روی شاخه‌های دارای SFU در بارکاری n-body است؛ عدد عملکردی قابل‌انتقال به بازی‌های OnePlus 15 منتشر نشده و نتیجهٔ واقعی هنوز باید اندازه‌گیری شود. 


## آزمایشگاه شیدر، انتخاب پروفایل و ارزیابی A/B

- [A840 Shader Laboratory](shader-lab/README-FA.md): چهار کرنل Rust-GPU برای recurrence، واگرایی، SSBO striding و shared-memory reduction؛ workflow مستقل، SPIR-V را برای Vulkan 1.3 اعتبارسنجی می‌کند.
- [راهبرد پروفایل‌های آزمایشی](EXPERIMENT-STRATEGY-FA.md): پروفایل‌های baseline، compute، graphics و full و گردش‌کار A/B سه‌تکراری را توضیح می‌دهد.
- [راهبرد زبان‌ها و ایده‌های نسل بعد](LANGUAGE-STRATEGY-FA.md): تصمیم Rust-GPU/Mojo/Blood/MLIR و فرصت‌های بزرگ‌تر پروژه را ثبت می‌کند.
- a840_autotune.py: از لاگ‌های Peanuts نسبت سرعت p95 فریم و GPU را با فاصلهٔ اطمینان و انتخاب‌گر UCB محاسبه می‌کند.

اجرای ارزیاب:

```bash
python3 performance/a840-forge/a840_autotune.py evaluate \
  --baseline base-1.log --baseline base-2.log --baseline base-3.log \
  --candidate compute-1.log --candidate compute-2.log --candidate compute-3.log \
  --candidate-id compute --workload-id ctr-nitro-track-01 \
  --output compute-result.json
```


## مقایسهٔ A/B داده‌های آزمایشگاه Android

خروجی JSON برنامهٔ Android را با ابزار `a840_android_ab.py` مقایسه کن. حداقل سه گزارش مستقل برای baseline و سه گزارش برای candidate لازم است. ابزار شناسهٔ دستگاه، پیکربندی Dispatch، وضعیت حرارتی، صحت خروجی و نام درایور را کنترل می‌کند:

```bash
python3 performance/a840-forge/a840_android_ab.py evaluate \
  --baseline baseline-1.json --baseline baseline-2.json --baseline baseline-3.json \
  --candidate candidate-1.json --candidate candidate-2.json --candidate candidate-3.json \
  --candidate-id compute-profile --workload-id adreno840-shaderlab \
  --output android-ab-result.json
```

نتیجه فقط وقتی به Turnip نسبت داده می‌شود که Vulkan در گروه candidate نام درایور Turnip را گزارش کند. نتایج درایور سیستم جداگانه علامت می‌خورند.
