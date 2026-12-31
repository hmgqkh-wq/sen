# راهبرد زبان‌ها و فناوری‌های کامپایلر

## تصمیم اجرایی

### Rust-GPU — فعال در آزمایشگاه

Rust-GPU ابزار ساخت Shader Lab است، نه جایگزین زبان Mesa. نسخهٔ v0.11.0 و toolchain مربوط به آن pin شده‌اند. چهار workload اولیه برای arithmetic recurrence، branch divergence، strided SSBO و shared-memory reduction ساخته شده‌اند. workflow مستقل، SPIR-V را تولید و با spirv-val برای Vulkan 1.3 اعتبارسنجی می‌کند.

خروجی این workflow هنوز روی گوشی اجرا نمی‌شود و افزایش سرعت را ثابت نمی‌کند؛ مرحلهٔ بعد باید runner واقعی Vulkan روی Adreno 840 باشد.

### Mojo — مسیر اکتشافی، نه dependency فعلی

Mojo برای محاسبات CPU/GPU و تولید کد سریع جالب است، اما در این مسیر، backend پایدار و قابل‌اتکای Vulkan برای Adreno 840 نداریم. تا زمانی که تولید SPIR-V سازگار با Vulkan، قابلیت اعتبارسنجی و اجرای KGSL روی گوشی از ابتدا تا انتها ثابت نشود، وارد build درایور یا pipeline اصلی نمی‌شود.

### Blood — رد برای مسیر حساس عملکرد

Blood جایگزین C/C++ درایور نیست و بلوغ، اکوسیستم و پشتیبانی موردنیاز برای Mesa/Turnip را ندارد. استفاده از آن به‌جای NIR یا IR3 ریسک بالایی ایجاد می‌کند و مسیر GPU جدیدی هم فراهم نمی‌کند؛ بنابراین وارد پروژه نمی‌شود.

### MLIR — زیرساخت تحقیق کامپایلر

MLIR زبان برنامه‌نویسی نیست؛ چارچوبی برای نمایش و تبدیل IRهای چندسطحی است. فرصت بلندمدت آن ساخت مدل جست‌وجوی بهینه‌سازی و تحلیل مستقل Shader IR است. اما نگاشت دقیق قابلیت‌های NIR/IR3 و حفظ semantics باید پیش از هر اتصال به درایور انجام شود. در مرحلهٔ نخست، انتخاب‌گر UCB و آزمایشگاه SPIR-V، دادهٔ لازم برای این تحقیق را فراهم می‌کنند.

## ایده‌های بزرگ‌تر با بیشترین ظرفیت

1. **On-device Vulkan Laboratory:** یک APK بومی Vulkan برای اجرای همین SPIR-Vها روی گوشی، ثبت timestamp query در GPU، اندازه‌گیری median/p95 و صحت‌سنجی خروجی‌ها. این مهم‌ترین شکاف فعلی پروژه است؛ بدون آن، تحقیق روی کرنل‌ها به دادهٔ واقعی A840 متصل نیست.
2. **Per-shader multi-versioning:** برای shaderهای پرتکرار، چند نسخهٔ NIR/IR3 بسازیم و با fingerprint شیدر، workload و وضعیت render pass آنها را از هم جدا کنیم. انتخاب نسخه باید از نتایج timestamp واقعی و با confidence کافی بیاید، نه از حدس مبتنی بر نام بازی.
3. **Occupancy-aware shader shaping:** به‌جای یک unroll budget سراسری، تعداد رجیستر، spill، تعداد دستور، latency و occupancy هر شیدر را در تصمیم کامپایلر وارد کنیم. unroll تنها وقتی بالا برود که مدل نشان دهد latency پنهان می‌شود و فشار رجیستر/Instruction Cache از سود بیشتر نمی‌شود.
4. **Memory-traffic minimization:** میزان جابه‌جایی داده میان GMEM، Sysmem، L2 و حافظهٔ اصلی را به هدف بهینه‌سازی تبدیل کنیم. کاهش render-target traffic، جلوگیری از resolveهای زودهنگام و انتخاب tile/attachment بر اساس طول عمر واقعی احتمالاً برای بازی‌های گرافیکی مهم‌تر از microbenchmarkهای محاسباتی است.
5. **Pipeline compilation engineering:** زمان کامپایل pipeline، cache hit/miss، stutter ناشی از ساخت pipeline و هزینهٔ CPU submit را هم‌اندازهٔ GPU time اندازه بگیریم. در بازی‌های emulator، CPU و driver overhead ممکن است گلوگاه اصلی باشند.
6. **Thermal-performance Pareto:** علاوه بر بیشینهٔ throughput، performance پایدار در دمای ثابت را بهینه کنیم. افزایش لحظه‌ای FPS که چند دقیقه بعد با throttling از بین می‌رود، بهبود واقعی تجربهٔ بازی نیست.

## اصل پذیرش

هیچ candidate صرفاً به‌خاطر سرعت بیشتر در CPU، OpenCL، یک GPU دیگر یا یک benchmark مصنوعی وارد build پیش‌فرض نمی‌شود. شرط پذیرش: صحت خروجی، A/B تکرارشونده روی گوشی هدف، سود در GPU timestamp، عدم افت frame pacing و نبود regression در workloadهای دیگر.
