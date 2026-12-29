# A840 FORGE — تحلیل لاگ Peanuts Native و مقایسهٔ A/B

این مرحله لاگ متنی Peanuts Native را به JSON نسخه‌دار تبدیل می‌کند تا نتایج اجرای واقعی OnePlus 15 مستقیماً وارد چرخهٔ تحلیل و مقایسه شوند.

## تحلیل یک اجرا

```bash
python3 performance/a840-forge/peanuts_log.py analyze --input peanuts.log --output a840-run.json
```

فایل gzip نیز پشتیبانی می‌شود. ابزار فقط داده‌هایی را استخراج می‌کند که واقعاً ثبت شده‌اند: زمان فریم، زمان GPU، GPU busy، FPS و آمار ارائه‌شده توسط Peanuts Native.

## مقایسهٔ دو اجرا

```bash
python3 performance/a840-forge/peanuts_log.py compare --baseline baseline.log --candidate candidate.log --output a840-ab.json
```

مقایسه تغییر درصدی شاخص‌ها و اختلاف متغیرهای محیطی غیر از کلید آزمایشی را گزارش می‌کند. یک جفت اجرا اثبات برتری نیست؛ حداقل سه اجرا برای هر حالت با ترتیب متناوب، شرایط یکسان و کنترل صحت تصویر لازم است.

## آنچه از لاگ Ori قابل‌استخراج بود

گزارش تجمیعی تا فریم ۳۰۰: زمان فریم p50/p95 برابر ۱۵٫۶۸/۲۰٫۸۷ ms؛ زمان GPU p50/p95 برابر ۱٫۱۷/۳٫۶۳ ms. گزارش pace: ۶۴٫۵ FPS و GPU busy برابر ۱٫۲/۱٫۴ ms در p50/p90. این اعداد به‌تنهایی گلوگاه یک Render Pass یا Shader را مشخص نمی‌کنند؛ ابزار سطح جزئیات را `aggregate_only` ثبت می‌کند.

## Capture عمیق‌تر با Mesa u_trace

برای اجرای تشخیصی جداگانه، Turnip از این متغیرها پشتیبانی می‌کند:

```text
MESA_GPU_TRACES=print_json
MESA_GPU_TRACEFILE=/storage/emulated/0/Android/data/dev.nxnative.android.peanuts/files/temp/01008DD013200000/a840-%p-%i.json.gz
TU_GPU_TRACEPOINT=-blit,+render_pass
```

`MESA_GPU_TRACEFILE` خروجی را به فایل می‌فرستد؛ `%p` و `%i` نام را به پردازش و Vulkan context وابسته می‌کنند. پسوند `.gz` به پشتیبانی zlib در Build نیاز دارد. مسیر نمونه از `files/temp` اپلیکیشن استفاده می‌کند و مجوز نوشتن باید در اجرای واقعی تأیید شود. فیلتر `-blit,+render_pass` blit را غیرفعال و render_pass را فعال می‌کند، اما سایر tracepointها را خودکار خاموش نمی‌کند. برای JSON معتبر در اجرای چند-context، `%i` لازم است؛ خروجی نهایی Vulkan برای تکمیل به destroy شدن VkDevice وابسته است.

پس از capture، JSON خام را در envelope مورد انتظار `utrace.py` قرار بده و تحلیل کن. این مرحله هنوز سیاست اجرایی Turnip را تغییر نمی‌دهد.

## محدودیت‌ها

- متن readiness شناسهٔ دقیق chip ID را نشان نمی‌دهد؛ آن را با manifest آرتیفکت Build تطبیق بده.
- `TU_A840_CONCURRENT_BINNING=1` فقط رسیدن درخواست به فرایند را ثابت می‌کند، نه فعال‌شدن مسیر در درایور.
- آمار تجمیعی GPU، شمارندهٔ Slice، پهنای‌باند حافظه، GMEM store/load یا فشار رجیستر Shader نیست.
- هیچ افزایش FPS بدون A/B کنترل‌شده ادعا نمی‌شود.
