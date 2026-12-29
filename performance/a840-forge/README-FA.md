# A840 FORGE — مرحلهٔ اول

این شاخهٔ آزمایشی فقط برای **Adreno 840 با شناسهٔ KGSL برابر `0xffff44050A31`** نوشته شده است. هیچ پشتیبانی یا سیاستی برای A810، A812، A825، A829، A830 یا A850 در این ابزار تعریف نشده است.

## اجزای فعلی

- `forge.py audit`: پروفایل واقعی A840 را از درخت Mesa می‌خواند، مقادیر GMEM/CCU/Slice/Wave را گزارش می‌کند، `supports_double_threadsize` را کنترل می‌کند و تناقض Concurrent Binning را تشخیص می‌دهد.
- `forge.py fix-concurrent-binning`: فقط یک قطعهٔ منبع دقیق و شناخته‌شده در `tu_device.cc` را اصلاح می‌کند. اصلاح idempotent و fail-closed است؛ اگر بلوک دقیقاً یک‌بار پیدا نشود، فایل تغییر نمی‌کند.
- `forge.py genome`: یک Trace نرمال‌شده با Schema نسخه‌دار را تحلیل می‌کند و Workload Genome می‌سازد. ورودی باید شناسهٔ دقیق A840 داشته باشد.
- `examples/a840-forge-trace.sample.json`: دادهٔ ساختگی برای تست Parser است؛ **از گوشی ضبط نشده و بنچمارک نیست**.

## اجرای ممیزی

پس از استخراج Mesa و اعمال Patch انتخابی:

```bash
python3 performance/a840-forge/forge.py audit --mesa-dir turnip_workdir/mesa
```

خروجی JSON است. کد خروجی `2` یعنی وضعیت ممیزی `blocked` است.

## اتصال به Build و اصلاح Concurrent Binning

در نسخهٔ فعلی `gen8-universal-plus` یک دستور اجباری `TU_DEBUG_NO_CONCURRENT_BINNING` بعد از تعریف Opt-in وجود دارد. این دستور گزینهٔ Opt-in را خنثی می‌کند.

فایل `patches/common/apply_common.sh` در مسیر امن A840 اکنون پس از اعمال Variant:

1. فقط برای `gen8-universal-plus` اصلاح محدود Concurrent Binning را اجرا می‌کند؛
2. ممیزی A840 را اجرا می‌کند؛
3. در صورت وضعیت `blocked`، Build را متوقف می‌کند؛
4. گزارش `a840-forge-audit.json` را در دایرکتوری Artifact می‌نویسد.

مسیر Legacy به `apply_common_legacy.sh` واگذار می‌شود و تغییری در آن ایجاد نشده است.

رفتار محافظه‌کارانه برای همهٔ دستگاه‌ها حفظ می‌شود. فقط ترکیب دقیق A840، KGSL و `TU_A840_CONCURRENT_BINNING=1` از Force-disable عبور می‌کند. این تغییر به‌تنهایی به معنی سود عملکردی نیست؛ فقط مسیر آزمایش Opt-in را از نظر کد قابل‌دسترسی می‌کند.

برای ممیزی دستی نیز می‌توان پس از Patch این فرمان را اجرا کرد:

```bash
python3 performance/a840-forge/forge.py audit --mesa-dir turnip_workdir/mesa
```

## Workload Genome Schema

`genome` ورودی `a840-forge-trace-v1` می‌گیرد. ساختار نمونه در `examples/` است. زمان‌های GPU فقط از فیلدهای زمان‌گیری‌شدهٔ ورودی پذیرفته می‌شوند. نسبت دستورها و پرچم‌های Shader صرفاً **شاخص تحقیق** هستند و گلوگاه اندازه‌گیری‌شده محسوب نمی‌شوند.

```bash
python3 performance/a840-forge/forge.py genome \
  --input examples/a840-forge-trace.sample.json \
  --output genome.json
```

## محدودیت مرحلهٔ اول

در این مرحله هنوز Collector درون Turnip/KGSL نوشته نشده است؛ ابزار فعلی ممیزی سورس، اصلاح یک تناقض شناخته‌شده و تحلیل Trace نرمال‌شده را فراهم می‌کند. هیچ تغییری در کامپایلر Shader یا تصمیم‌های رندر اعمال نمی‌شود. ابتدا باید این پایه با Build پین‌شده و تست روی A840 تأیید شود.
