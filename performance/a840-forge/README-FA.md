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

این مرحله هنوز Collector درون Turnip/KGSL ندارد و تصمیم‌های کامپایلر یا رندر را تغییر نمی‌دهد. گام بعدی، جمع‌آوری دادهٔ واقعی GPU با provenance روشن (شناسهٔ دستگاه، commit، variant، زمان GPU، شمارنده‌های در دسترس و رویدادهای Pipeline) است؛ پس از آن می‌توان سراغ Counterfactual Optimization، تحلیل Slice interference و بهینه‌سازی مسیرهای Shader/GMEM رفت. هیچ ادعای FPS یا سود عملکردی بدون اندازه‌گیری واقعی ثبت نمی‌شود.


## بسته‌بندی دقیق بازه‌های GMEM برای A840

`apply_a840_gmem_packing.py` ابتدا طرح upstream و دو ترتیب قطعی (بزرگ‌ترین `cpp` اول و شروع زودتر طول عمر اول) را ارزیابی می‌کند. سپس برای Render Passهایی با حداکثر ۱۲ درخواست GMEM، یک حل‌گر دقیق برنامه‌ریزی پویا اجرا می‌کند: هر Slot می‌تواند به چند Attachment اختصاص یابد، به شرط آن‌که هیچ دو بازهٔ Subpass آن‌ها هم‌پوشانی نداشته باشد. هزینهٔ هر Slot برابر بیشترین `cpp` اعضای آن است و حل‌گر مجموع این هزینه‌ها را کمینه می‌کند. برای Render Passهای بزرگ‌تر، همان دو ترتیب قطعی حفظ می‌شوند.

این مرحله پس از کاندیدهای GMEM و فقط برای شناسهٔ دقیق `0xffff44050A31` اجرا می‌شود. برای استفاده از آن، یکی از ورودی‌های موجود `a840_gmem_maximize` یا `a840_gmem_lifetime_alias` باید روشن باشد. حالت exact در زمان ساخت Render Pass اجرا می‌شود؛ هیچ فرمان GPU یا Query جدیدی اضافه نمی‌کند. در صورت انتخاب طرح بهتر، پیام `[A840-FORGE][GMEM-EXACT]` هزینهٔ `cpp`، تعداد Slotها و Slotهایی را که ظرفیتشان به‌دلیل اختلاف `cpp` ارتقا یافته گزارش می‌کند.

کاهش مجموع `cpp` فقط کاهش ظرفیت رزروشدهٔ مدل GMEM است؛ معادل FPS یا GPU-time نیست و باید روی همان صحنه و همان تنظیمات، با و بدون کاندید مقایسه شود.
