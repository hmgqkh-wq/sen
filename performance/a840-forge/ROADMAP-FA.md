
### 1.1 Peanuts Native feedback ingestion — افزوده شد

- `performance/a840-forge/peanuts_log.py` لاگ واقعی Peanuts Native را به JSON نسخه‌دار تبدیل می‌کند.
- `analyze` آمار frame/GPU/pace را استخراج و سطح پوشش trace را مشخص می‌کند.
- `compare` تغییرات baseline/candidate را محاسبه و اختلاف تنظیمات محیطی را آشکار می‌کند.
- `TU_A840_CONCURRENT_BINNING=1` به‌عنوان درخواست ثبت می‌شود، نه اثبات فعال‌شدن قابلیت.
- این مرحله ابزار تحلیل است و به‌تنهایی عملکرد درایور را تغییر نمی‌دهد.
