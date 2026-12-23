# Юнилос Астра-Дабл (5–10, самотёк) — Реверс-инжиниринг платы и контроллер на ESP32

Проект создан на основе полного разбора и диагностики штатного блока управления септиком **Юнилос Астра-Дабл 5–10 (самотёк)** с целью:
1. Полностью восстановить и документировать логику работы оригинальной платы.
2. Собрать надёжную замену / умный контроллер на **ESP32** с повторением реальных порогов давления и гистерезиса, веб-интерфейсом и уведомлениями в Telegram.

---

## Текущий статус проекта

- [x] Определена точная элементная база платы (`MPX5050GP`, `MAX944CPD`, `SN74AC00N`, `MFM-05-5`, 2 реле 5 В, транзисторы КТ815).
- [x] Получены официальные схемы производителя (принципиальная и монтажная PDF для «АСТРА-ДАБЛ-5-10 самотёк»).
- [x] Штатная плата запущена на столе; проверено питание логики (**4,9 В**) и исправность всех 4 компараторов `MAX944CPD`.
- [x] Сняты первичные пороги срабатывания реле и аварийной лампы на подъёме и спаде давления (`data/astra_thresholds_measured.xlsx`).
- [ ] **Следующий шаг:** уточнить методику/единицы в таблице замеров (см. [docs/next-steps.md](docs/next-steps.md)), подтвердить привязку клемм компрессоров 1/2 и аварийной лампы, снять рабочее давление на станции.
- [ ] Обновить пороги и конечную логику в прошивке `firmware/esp32_controller/esp32_controller.ino` на основе подтверждённых замеров и откалибровать АЦП ESP32.

---

## Структура проекта

```text
unilos-astra-esp32/
├── README.md                              # Этот файл — обзор и навигация
├── docs/
│   ├── hardware-analysis.md               # Устройство оригинальной платы, микросхемы, делитель, клеммы, тумблеры
│   ├── measurements.md                    # Все замеры компараторов, порогов и разбор astra_thresholds_measured.xlsx
│   ├── esp32-design.md                    # Архитектура ESP32, распиновка GPIO, делитель 10k/20k, безопасность
│   ├── bom.md                             # Список комплектующих (BOM) и переиспользование узлов
│   ├── next-steps.md                      # Чёткий план дальнейших действий и открытые вопросы
│   ├── schematics/                        # Официальные PDF-схемы и сгенерированные схемы подключения
│   └── attachments/                       # Фото платы, микросхем под микроскопом, схем и видео станции
├── data/
│   ├── astra_thresholds_template.xlsx     # Исходный шаблон таблицы замеров
│   └── astra_thresholds_measured.xlsx     # Заполненные замеры со стенда
├── firmware/
│   ├── esp32_calibration/                 # Безопасный диагностический скетч (только чтение давления в Serial)
│   └── esp32_controller/                  # Полный скетч ESP32 (Web UI + Telegram + автомат фаз)
└── archive/
    └── perplexity/                        # Полный архив исходного диалога (70 ходов с рассуждениями и кодом)
```

---

## Ключевые документы

- **Инженерный аудит и корректировки:** [docs/audit-and-corrections.md](docs/audit-and-corrections.md)
- **Итоговая схема подключения (v3, `XGZP6847D`):** [PNG](docs/schematics/esp32_xgzp6847d_wiring.png) · [SVG](docs/schematics/esp32_xgzp6847d_wiring.svg) *(старые PNG Perplexity не использовать!)*
- **Схема сборки и компоновки внутри корпуса (①–⑫ + шаги):** [PNG](docs/schematics/assembly_layout.png) · [SVG](docs/schematics/assembly_layout.svg) · [3D-превью](cad/assembly_3d_preview.png)
- **Схема разводки по платам и клеммам (Плата 1 / Плата 2 / TB-1512):** [PNG](docs/schematics/pcb_wiring_boards.png) · [SVG](docs/schematics/pcb_wiring_boards.svg)
- **Наглядная физическая иллюстрация сборки внутри корпуса:** [esp32_physical_assembly.png](docs/schematics/esp32_physical_assembly.png)
- **3D-макет корпуса для слайсера:** [cad/README.md](cad/README.md) · [enclosure_base.stl](cad/enclosure_base.stl) · [enclosure_lid.stl](cad/enclosure_lid.stl) · [enclosure_assembly.3mf](cad/enclosure_assembly.3mf)
- **Анализ оригинальной платы:** [docs/hardware-analysis.md](docs/hardware-analysis.md)
- **Замеры и пороги:** [docs/measurements.md](docs/measurements.md)
- **Архитектура ESP32 (v3):** [docs/esp32-design.md](docs/esp32-design.md)
- **Комплектующие (BOM, с нуля):** [docs/bom.md](docs/bom.md)
- **План следующих шагов:** [docs/next-steps.md](docs/next-steps.md)
- **Прошивка ESP32 (v3, `XGZP6847D` + OTA):** [firmware/esp32_controller/esp32_controller.ino](firmware/esp32_controller/esp32_controller.ino)
- **Архив диалога (с рассуждениями):** [archive/perplexity/dialog_with_reasoning.md](archive/perplexity/dialog_with_reasoning.md)

---

## Важное предупреждение по безопасности

> Клеммные колодки, тумблеры, неоновые лампы и силовые дорожки платы находятся под **сетевым напряжением 220 В**.
> Все прозвонки, перекоммутации и пайку выполнять только при полностью обесточенном блоке и отключённых вилках компрессоров.
> Перед запуском прошивки на ESP32 сначала использовать `firmware/esp32_calibration/esp32_calibration.ino` (или `CALIBRATION_ONLY = true`) с отключёнными компрессорами.
