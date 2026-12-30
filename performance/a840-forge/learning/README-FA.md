# A840 FORGE — شاخهٔ آزمایشگاه یادگیری مهندسی

این شاخه یک محیط مستقل برای ارتقای روش تحقیق و انتخاب آزمایش‌های A840 FORGE است. این شاخه وزن‌ها یا سازوکار داخلی مدل زبانی را تغییر نمی‌دهد؛ در عوض، دانش آزمایش‌های درایور را به دادهٔ ساخت‌یافته و قابل بازبینی تبدیل می‌کند.

## اجزای اولیه

- `learning_lab.py`: اعتبارسنجی شواهد A/B، مقایسهٔ paired، برآورد بازهٔ bootstrap، کنترل correctness و رتبه‌بندی فرضیه‌ها با UCB.
- `learning/hypotheses.json`: دفتر فرضیه‌های تحقیقاتی، ریسک، هزینه، معیار موفقیت و شواهد الزامی.
- `learning/history.json`: تاریخچهٔ خالی شروع کار؛ هیچ دادهٔ ساختگی عملکردی در آن وجود ندارد.
- `tests/test_learning_lab.py`: آزمون‌های کنترل کیفیت روش رتبه‌بندی و تحلیل.
- `.github/workflows/a840-learning-lab.yml`: CI مستقل این شاخه؛ تست و گزارش تولید می‌کند و هیچ درایوری برای گوشی نمی‌سازد.

## قرارداد شواهد

هر اجرای baseline/candidate باید یک جفت `pair_id` داشته باشد و در این ویژگی‌ها کاملاً برابر باشد: دستگاه، workload و hash آن، تنظیمات و hash آن، باند حرارتی، نسخهٔ benchmark و commit پایهٔ Mesa. نمونه‌های نامنطبق حذف و گزارش می‌شوند؛ کمبود جفت کافی باعث شکست تحلیل می‌شود.

برای هر بازو، یک رکورد JSONL با schema برابر `a840-forge-run-v1` ثبت می‌شود. نمونهٔ ساختار:

```json
{
  "schema": "a840-forge-run-v1",
  "experiment_id": "exp-001",
  "hypothesis_id": "GMEM-MAXMIN-CAPACITY",
  "pair_id": "scene-01-repeat-01",
  "arm": "baseline",
  "device_id": "adreno-840-device-A",
  "workload_id": "fixed-scene-01",
  "workload_hash": "sha256:...",
  "settings_hash": "sha256:...",
  "thermal_band": "stable",
  "benchmark_version": "bench-1",
  "mesa_commit": "6bdce2d3...",
  "correctness_passed": true,
  "samples": {
    "gpu_frame_time_ns": [9000000, 9100000, 9050000],
    "frame_time_ns": [10000000, 10100000, 10050000],
    "shader_instruction_count": [120, 121, 119],
    "max_vgpr": [32, 32, 33]
  }
}
```

رکورد candidate همان pair را با `arm: candidate` تکمیل می‌کند. مقادیر مثال صرفاً شرح schema هستند و benchmark واقعی محسوب نمی‌شوند.

## تصمیم‌گیری

- correctness شکست‌خورده، رد قطعی است.
- ناسازگاری در قرارداد مقایسه، از ادغام نتایج جلوگیری می‌کند.
- پسرفت در p95 فراتر از حد مجاز، حتی با p50 بهتر، رد می‌شود.
- تنها زمانی نتیجه «بهبود کنترل‌شدهٔ امیدوارکننده» می‌گیرد که حداقل تعداد جفت‌ها کامل باشد، میانهٔ بهبود مثبت باشد و بازهٔ bootstrap جفت‌شده صفر را قطع نکند.
- تعداد دستورهای shader، اندازهٔ ISA و VGPR معیارهای ساختاری‌اند؛ به‌تنهایی اثبات FPS نیستند.

رتبه‌بندی UCB، فرضیه‌های بدون داده را برای اکتشاف نگه می‌دارد و از نتایج قبلی برای بهره‌برداری/اکتشاف استفاده می‌کند. این ابزار خودش patch را تغییر یا merge نمی‌کند؛ تصمیم‌های منبع کد همچنان به review و gateهای صحت نیاز دارند.

## اجرا

```bash
python3 -m unittest discover -s tests -p 'test_learning_lab.py' -v
python3 performance/a840-forge/learning_lab.py validate-catalog --catalog performance/a840-forge/learning/hypotheses.json
python3 performance/a840-forge/learning_lab.py rank --catalog performance/a840-forge/learning/hypotheses.json --history performance/a840-forge/learning/history.json --output learning-priority.json
python3 performance/a840-forge/learning_lab.py compare --input experiment.jsonl --output comparison.json --min-pairs 5
```

این چارچوب تحلیل آزمایش را خودکار می‌کند؛ شبیه‌ساز Adreno 840 یا جایگزین اندازه‌گیری فیزیکی GPU نیست.
