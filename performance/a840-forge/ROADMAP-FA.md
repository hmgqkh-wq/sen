
### 1.1 Peanuts Native feedback ingestion — افزوده شد

- `performance/a840-forge/peanuts_log.py` لاگ واقعی Peanuts Native را به JSON نسخه‌دار تبدیل می‌کند.
- `analyze` آمار frame/GPU/pace را استخراج و سطح پوشش trace را مشخص می‌کند.
- `compare` تغییرات baseline/candidate را محاسبه و اختلاف تنظیمات محیطی را آشکار می‌کند.
- `TU_A840_CONCURRENT_BINNING=1` به‌عنوان درخواست ثبت می‌شود، نه اثبات فعال‌شدن قابلیت.
- این مرحله ابزار تحلیل است و به‌تنهایی عملکرد درایور را تغییر نمی‌دهد.

### 1.2 A840 GMEM lifetime-slot capacity promotion — کاندید آزمایشی

- فایل `performance/a840-forge/optimize_a840_gmem_lifetime.py` مسیر `tu_gmem_alloc()` را در Mesa پین‌شده اصلاح می‌کند.
- اگر عمر دو Attachment در Subpassها هم‌پوشانی نداشته باشد و هیچ Slot هم‌اندازه یا بزرگ‌تری آزاد نباشد، بزرگ‌ترین Slot کوچک‌تر می‌تواند برای ظرفیت جدید ارتقا پیدا کند؛ در نتیجه دو Attachment از یک GMEM offset استفاده می‌کنند.
- انتخاب Best-fit موجود برای Slotهای هم‌اندازه/بزرگ‌تر حفظ شده و ارتقا فقط با ورودی مستقل Workflow فعال می‌شود.
- Guard شناسهٔ دقیق Adreno 840 دارد؛ مسیر غیرفعال و GPUهای دیگر از ارتقا استفاده نمی‌کنند.
- در صورت رخ‌دادن ارتقا، پیام `[A840-FORGE][GMEM-LIFETIME]` تعداد Slotهای ارتقایافته را گزارش می‌کند.
- این تغییر با بهینه‌ساز Exact GMEM مکمل است، اما هنوز افزایش FPS اثبات نشده؛ نتیجه باید روی صحنهٔ ثابت و GPU-bound گوشی اندازه‌گیری شود.
