# پروفایل هدف Adreno 840 برای RIFT

این پروفایل، یک مجموعه دادهٔ سخت‌افزاری مستقل در کد RIFT است. هیچ کد اجرایی
Mesa/Turnip به RIFT اضافه نشده است. مقادیر ایستا از ورودی Adreno 840 در جدول
عمومی Freedreno استخراج شده‌اند:
https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/+/f1ec46beaa6739fb15de953e6f4dc679b4e8c07f/src/freedreno/common/freedreno_devices.py

موارد ثبت‌شده شامل شناسهٔ تراشه، نسل A8xx Gen2، شش CCU، سه slice، ۳۲ KiB
حافظهٔ shared به‌ازای workgroup، wave granularity برابر ۲، مقدار ۱۲۸ برای
`reg_size_vec4`، dual-wave dispatch، محدودیت double-threadsize، quirk مربوط
به narrowing در SALU، و قیود پایهٔ tiling گرافیکی است.

این مقادیر، feature/constraintهای هدف هستند؛ به‌تنهایی ظرفیت اشغال wave،
تعداد registerهای قابل‌استفاده برای هر shader، یا سود یک بهینه‌سازی خاص را
ثابت نمی‌کنند. `register_size_vec4` عمداً بدون تبدیل به تعداد scalar lane
ذخیره شده است تا معنای دقیق فیلد منبع جعل نشود.

GMEM از جدول ثابت وارد نمی‌شود. `identify_adreno_target` اندازه و آدرس آن را
از `KGSL_DEVICE_INFO` همان دستگاه می‌گیرد و در صورت صفر بودن اندازه، آن را
نامعلوم اعلام می‌کند. در نتیجه مقدار ۱۸ MiB گزارش‌شده در یک گوشی به همهٔ
نمونه‌های A840 تعمیم داده نمی‌شود.

گام بعدی استفاده از این profile در مدل هزینهٔ compiler، register-pressure
analysis و انتخاب launch geometry است. تا زمانی که codegen و آزمون native
روی دستگاه وجود نداشته باشد، هیچ policy این profile ادعای بهبود FPS ندارد.
