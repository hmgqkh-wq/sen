# قرارداد اولیهٔ رجیسترهای Compute برای Adreno 840

**وضعیت:** نقشهٔ رجیستر مرجع و packet framing در کد RIFT ثبت شده؛ dispatch و معنای همهٔ stateها هنوز روی Adreno 840 اعتبارسنجی نشده‌اند.

## منبع نقشه

offsetهای allow-list این مرحله از metadata خانوادهٔ A8XX در فایل عمومی
`AdrenoA8xxRegs.h` پروژهٔ Snapintosh استخراج و به‌صورت مستقل در RIFT بازنویسی شده‌اند:

- فایل مرجع: https://github.com/Snapintosh/Snapintosh/blob/main/gpu/adreno-kext/include/AdrenoA8xxRegs.h
- blob شناسه: `dcda22c3d165eacacb04c86224ea829e5adb0ca1`
- این header داده‌های رجیستر/packet را از metadata خانوادهٔ A8XX تولید می‌کند. این منبع سند رسمی Qualcomm نیست و به‌تنهایی ثابت نمی‌کند که تمام stateها روی مدل Adreno 840 کار می‌کنند.

RIFT هیچ سورس Mesa/Turnip یا کد Snapintosh را به runtime اضافه نمی‌کند. تنها offsetها و ساختارهای عددی موردنیاز، با پیاده‌سازی مستقل ثبت شده‌اند.

## رجیسترهای context مجاز در این مرحله

offsetها بر حسب واحد dword هستند.

| رجیستر | offset | پهنا |
|---|---:|---:|
| SP_CS_CNTL_0 | 0x0A9B0 | 32 |
| SP_CS_CNTL_1 | 0x0A9B1 | 32 |
| SP_CS_PROGRAM_COUNTER_OFFSET | 0x0A9B3 | 32 |
| SP_CS_BASE | 0x0A9B4 | 64 |
| SP_CS_PVT_MEM_PARAM | 0x0A9B6 | 32 |
| SP_CS_PVT_MEM_BASE | 0x0A9B7 | 64 |
| SP_CS_PVT_MEM_SIZE | 0x0A9B9 | 32 |
| SP_CS_CONFIG | 0x0A9BB | 32 |
| SP_CS_INSTR_SIZE | 0x0A9BC | 32 |
| SP_CS_PVT_MEM_STACK_OFFSET | 0x0A9BD | 32 |
| SP_CS_CONST_CONFIG | 0x0A9CD | 32 |
| SP_CS_NDRANGE_0..6 | 0x0A9D4..0x0A9DA | 32 each |
| SP_CS_WGE_CNTL | 0x0A9DB | 32 |
| SP_CS_KERNEL_GROUP_X/Y/Z | 0x0A9DC..0x0A9DE | 32 each |
| SP_CS_NDRANGE_7 | 0x0A9DF | 32 |
| SP_CS_UAV_BASE | 0x0A9F8 | 64 |
| SP_CS_USIZE | 0x0AA00 | 32 |
| SP_MODE_CNTL | 0x0AB00 | 32 |
| SP_UPDATE_CNTL | 0x0AB1F | 32 |

ترتیب دقیق این است: `SP_CS_NDRANGE_0..6` در 0x0A9D4..0x0A9DA، سپس
`SP_CS_WGE_CNTL` در 0x0A9DB، `SP_CS_KERNEL_GROUP_X/Y/Z` در
0x0A9DC..0x0A9DE و در پایان `SP_CS_NDRANGE_7` در 0x0A9DF. این تفکیک
در allow-list و builder هندسه نیز به‌صورت offsetهای مجزا حفظ شده است.

## Type-4 packet support

RIFT اکنون:
- Type-4 header را با count parity و register-offset parity می‌سازد و اعتبارسنجی می‌کند.
- فقط context registerهای allow-list بالا را برای chip ID دقیق `0x44050A31` می‌پذیرد.
- برای رجیسترهای آدرس ۶۴ بیتی فقط نوشتن جفت دو dword متوالی را مجاز می‌کند.
- هر register ناشناخته، global register، chip ID دیگر، packet ناقص یا مقدار count نامعتبر را رد می‌کند.

این writer فقط **packet framing** و allow-list رجیستر را اثبات می‌کند. مقدار صحیح هر رجیستر، ترتیب لازم برای state setup، PM4 packetهای بارگذاری shader، descriptor/UAV ABI، scoreboard/hazard، و ترتیب dispatch هنوز باید جداگانه اعتبارسنجی شوند. این stream در نسخهٔ فعلی به KGSL ارسال نمی‌شود.

## گام لازم برای اولین compute

پیش از ساخت stream قابل‌اجرا باید native shader binary با encoding و ABI تأییدشده داشته باشیم؛ سپس باید مجموعهٔ دقیق state registerها، بارگذاری shader از مسیر `CP_LOAD_STATE6`، setup حافظهٔ خروجی و descriptorها، NDRange و `CP_EXEC_CS` را با یک kernel sentinel کوچک روی همین دستگاه ثابت کنیم. فقط پذیرش ioctl یا کامل‌شدن timestamp کافی نیست؛ خروجی GPU باید با CPU oracle برابر باشد.


## NDRange و CP_EXEC_CS: fragment هندسهٔ dispatch

مرحلهٔ بعد، یک builder و validator مستقل برای fragment هندسه اضافه کرده است. قرارداد فعلی شامل ۱۱ نوشتن register است:
`SP_CS_NDRANGE_0..7` و `SP_CS_KERNEL_GROUP_X/Y/Z`. سپس packet
`CP_EXEC_CS` با payload چهار dword (dword صفر رزرو و سه workgroup count)
قرار می‌گیرد.

این builder:
- فقط chip ID برابر `0x44050A31` را می‌پذیرد.
- dimension را 1 تا 3، اندازهٔ هر محور local را 1 تا 1024، و حاصل‌ضرب کل invocationها را حداکثر 1024 محدود می‌کند.
- برای محورهای خارج از dimension، local size و workgroup count را دقیقاً 1 می‌خواهد.
- global size را با ضرب 64بیتی محاسبه و overflow سی‌ودوبیتی را رد می‌کند.
- با مقایسهٔ تمام register writes و payloadِ `CP_EXEC_CS`، نسخهٔ serialized را مستقل اعتبارسنجی می‌کند.

این fragment تنها هندسه را پوشش می‌دهد؛ **هیچ shader code، program base، constant/UAV descriptor، private memory یا synchronization قبل از dispatch را بارگذاری نمی‌کند** و بنابراین IB قابل‌ارسال نیست. کد عمداً آن را به runtime KGSL متصل نکرده است.

منطق تطبیق NDRange و سه workgroup register با packet `CP_EXEC_CS` از metadata A8XX و یک validator مستقل A8XX به‌عنوان reference ساختاری استخراج شده است؛ هنوز روی Adreno 840 اجرا نشده است. منبع validator مرجع:
https://github.com/Snapintosh/Snapintosh/blob/940eeb95ba637528dc45ba098e6b8091163dd489/compat/adreno-ib-command/validate.c


## بارگذاری shader image از مسیر CP_LOAD_STATE6_FRAG

builder محدود `make_adreno840_compute_shader_image_load` یک packet چهار dword
می‌سازد:
- Type-7 opcode برابر `CP_LOAD_STATE6_FRAG` و سه dword payload.
- `state_type=ST_SHADER`، `state_src=SS6_INDIRECT`، `state_block=SB6_CS_SHADER`
  و `dst_off=0`.
- نشانی GPU به شکل low/high dword.
- `num_unit=ceil(image_bytes/128)`؛ مقدار صفر یا بیش از 1023 رد می‌شود.
- pointer باید حداقل dword-aligned باشد و allocation باید تمام واحد 128بایتی
  آخر را پوشش دهد؛ overflow بازهٔ GPU نیز رد می‌شود.

این گام از قالب `CP_LOAD_STATE6_FRAG` برای state-block کامپیوت و اندازه‌گیری
واحدهای بارگذاری shader در metadata عمومی A8XX و نمونهٔ مستقل QCOM compute
reference استخراج شده است. این alignment مربوط به pointer بارگذاری state است؛
محدودیت‌های alignment برای `SP_CS_BASE` یک رجیستر مجزا و قاعدهٔ متفاوت دارد.

validator همهٔ فیلدهای packet را با metadata موردانتظار بازسازی و تطبیق می‌دهد.
این قابلیت فقط packet بارگذاری را تولید می‌کند؛ اعتبار ISA، program base،
register ABI، scratch/stack و صحت اجرای shader را ثابت نمی‌کند و هنوز به KGSL
متصل یا روی دستگاه submit نشده است.

مراجع ساختاری:
- https://github.com/Snapintosh/Snapintosh/blob/940eeb95ba637528dc45ba098e6b8091163dd489/compat/adreno-submit.h
- https://github.com/tinygrad/tinygrad/blob/869256b096aeeb25b310b1f4c7515265512b7841/tinygrad/runtime/ops_qcom.py


## اتصال program base به shader-load packet

یک plan محدودتر، سه state وابسته به یک image واحد را با هم می‌سازد:
1. `SP_CS_PROGRAM_COUNTER_OFFSET = 0` برای ورود از ابتدای image.
2. `SP_CS_BASE` با جفت کامل آدرس GPU.
3. `SP_CS_INSTR_SIZE = ceil(image_bytes/128)`.
4. `CP_LOAD_STATE6_FRAG` به همان آدرس، با همان تعداد واحد 128بایتی.

برخلاف alignment چهار‌بایتی load-state source، مرجع A8XX برای
`SP_CS_BASE` alignment برابر 256 بایت اعلام می‌کند؛ plan ترکیبی شرط قوی‌تر
را اعمال می‌کند تا یک آدرس هم‌زمان برای base و load-state معتبر باشد.

خروجی این plan یازده dword است و فقط image binding را پوشش می‌دهد. stateهای
register footprint، thread size، constant RAM، private stack، UAV/descriptor،
hazard و synchronization همچنان بیرون از آن‌اند؛ بنابراین dispatch یا submission
از این plan به‌تنهایی مجاز نیست.


## A8XX DESC_BUFFER برای یک UAV از نوع R32_UINT

مرحلهٔ بعد، encoder محدودی برای descriptorهای buffer اضافه می‌کند. قرارداد فعلی
فقط **R32_UINT** با یک عنصر چهار‌بایتی را پوشش می‌دهد تا حداقل مسیر SSBO قابل
آزمون باشد.

هر descriptor دقیقاً ۶۴ بایت (۱۶ dword) دارد:
- DW0: `INSTANCE_DESC_BASE_LO`؛ byte address پایین.
- DW1: `INSTANCE_DESC_BASE_HI | TYPE=TEX_BUFFER | STRUCTSIZETEXELS=1`.
- DW2: `NUM_ELEMENTS = size_bytes / 4`؛ فیلد ۳۲بیتی مستقل، نه WIDTH/HEIGHT.
- DW3: `FMT=FMT6_32_UINT`, `SWAP=WZYX` و swizzle برابر X/0/0/1.
- DW4..15: صفر؛ فیلدهای `TILE_MODE` در metadata فقط برای variantهای texture/weight تعریف شده‌اند، نه `DESC_BUFFER`.

این تفاوت مهم است: variant مربوط به `DESC_BUFFER` در A8XX، DW0 را با
`INSTANCE_DESC_BASE_LO` به‌صورت byte address تفسیر می‌کند؛ بافر را نباید
به اشتباه با فیلد BASE_LO مخصوص texture که ۶۴‌بایتی align می‌شود encode کرد.
برای نوع دادهٔ R32، encoder به‌صورت محافظه‌کارانه آدرس buffer را حداقل ۴‌بایتی
align می‌کند و بازهٔ GPU را در فضای آدرس ۴۹بیتی کنترل می‌کند.

State fragment شامل:
1. `SP_UPDATE_CNTL`: علامت‌گذاری CS_STATE و CS_UAV و سپس پاک‌کردن update bits.
2. `SP_CS_UAV_BASE`, `SP_CS_USIZE` و `SP_CS_CONFIG.NUAV/ENABLED`.
3. `CP_LOAD_STATE6_FRAG` با `ST_UAV + SS6_INDIRECT + SB6_CS_SHADER`
   و count برابر تعداد descriptorها.

تعداد descriptorها فعلاً ۱ تا ۱۲۷ محدود است، مطابق فیلد ۷بیتی
`SP_CS_USIZE` و `SP_CS_CONFIG.NUAV`. descriptor table باید ۶۴‌بایتی
align باشد و تمام entryها در allocation ثبت‌شدهٔ KGSL قرار بگیرند؛ خود
encoder تنها آدرس/اندازه را کنترل می‌کند و مالکیت allocation را runtime باید
تضمین کند.

این implementation مستقل در RIFT نوشته شده و به Mesa/Turnip وابستگی ندارد.
ساختار فیلدها از metadata عمومی A8XX descriptor XML و تجربهٔ تست Adreno 840
برای اهمیت `NUM_ELEMENTS` به دست آمده؛ این کد هنوز روی گوشی submit یا با
shader بومی مصرف نشده است. در این نقطه فقط descriptor encoding و PM4 binding
قابل‌اعتبارسنجی host-side هستند.

مراجع metadata:
- https://github.com/beagleboard/linux/blob/e771677c937da5808f7b6c1f0e4a97ec1a84f8a8/drivers/gpu/drm/msm/registers/adreno/a8xx_descriptors.xml
- https://github.com/Snapintosh/Snapintosh/blob/main/gpu/adreno-kext/include/AdrenoA8xxRegs.h
- https://github.com/The412Banner/Banners-Turnip/blob/7e8d9f82c9b197ca6beb939d17ae61577f58885d/patches/one/dd/fdl/0001-fdl-a8xx-buffer-num-elements.patch
