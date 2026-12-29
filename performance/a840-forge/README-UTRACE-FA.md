# A840 FORGE — GPU Trace Analyzer

این افزونهٔ مستقل، خروجی JSON واقعی Mesa `u_trace` را تحلیل می‌کند. فقط فاصلهٔ زمانی جفت‌شدهٔ رویدادهای `start_*` و `end_*` را گزارش می‌کند؛ از `batch.duration_ns` به‌عنوان GPU Busy یا FPS استفاده نمی‌کند.

## گرفتن Trace از Turnip

در پروفایل بازی Peanuts Native، درایور `gen8-universal-plus` را نگه دار و فقط این متغیرهای محیطی را برای یک اجرای تشخیصی اضافه کن:

```text
MESA_GPU_TRACES=print_json
MESA_GPU_TRACEFILE=/مسیر-قابل-نوشتن/a840-%p-%i.json
```

`%p` و `%i` باعث جداشدن فایل بر اساس پردازش و Vulkan context می‌شوند. مسیر باید برای خود پردازش بازی قابل‌نوشتن باشد. اگر Peanuts Native امکان تعیین مسیر فایل قابل‌نوشتن را نمی‌دهد، این capture را فعلاً فعال نکن؛ خروجی JSON روی stdout هم ممکن است در لاگ میزبان ثبت شود، اما ممکن است چند context آن را به JSON نامعتبر تبدیل کنند.

برای JSON نهایی، برنامه باید Vulkan device را destroy کند؛ در غیر این صورت ممکن است فایل ناقص بماند. u_trace هر batch را flush می‌کند، بنابراین ممکن است بخشی از trace حتی در capture ناقص باقی بماند.

## آماده‌سازی ورودی

فایل خام Mesa را در envelope زیر قرار بده؛ مقادیر provenance را از همان Build و اجرای واقعی پر کن. فایل نمونهٔ `examples/a840-forge-utrace.sample.json` صرفاً دادهٔ ساختگی برای آزمون parser است و نباید به‌عنوان نتیجهٔ گوشی استفاده شود.

```json
{
  "schema": "a840-forge-utrace-v1",
  "device": {"chip_id": "0xffff44050a31"},
  "provenance": {"mesa_commit": "...", "variant": "gen8-universal-plus", "game": "Ori"},
  "trace": []
}
```

آرایهٔ `trace` همان آرایهٔ top-level خروجی `print_json` است.

## تحلیل

```bash
python3 performance/a840-forge/utrace.py --input a840-capture.json --output a840-report.json
```

این ابزار render pass و compute را فقط وقتی جفت start/end موجود باشد زمان‌سنجی می‌کند. رخدادهای ناقص را در هشدارها گزارش می‌دهد. جمع زمان intervalها ممکن است هم‌پوشانی داشته باشد و معیار utilization کل GPU نیست.

## مبنای فنی

- Mesa u_trace از `MESA_GPU_TRACES=print_json`، `MESA_GPU_TRACEFILE` و tracepointهای Turnip پشتیبانی می‌کند.
- JSON u_trace شامل frame، batch، event، `time_ns` و `params` است.
- `duration_ns` در سطح batch اختلاف زمان ابتدا و انتهای trace batch است؛ این ابزار آن را صریحاً `batch_trace_span_ns` می‌نامد، نه GPU busy.
- شمارنده‌های سخت‌افزاری خام در بسیاری از مسیرهای Freedreno نیازمند دسترسی privileged هستند؛ این مرحله به آن‌ها وابسته نیست.
