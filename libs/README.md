# Библиотеки Lattice

Библиотеки в `libs/` не зависят от runtime ядра (`Lattice` shared library) и могут использоваться отдельно как обычные C++-библиотеки и xmake-пакеты.

| Библиотека | Назначение | Зависимости в `libs/` | Тесты |
| --- | --- | --- | --- |
| `lattice-tools` | Заголовочные утилиты: `Value`, `Exception`, `Param`, `TableAPI`, `Color`, `ObjectRegistry`, `TextFormatter`, `TreeFormatter`, `TableFormatter` | — | `lattice-tools.tests` |
| `lattice-messages` | Потокобезопасная шина структурных сообщений с фильтрами подписки | `lattice-tools` | `lattice-messages.tests` |
| `lattice-logger` | Консольный и файловый логгер поверх `lattice-messages` | `lattice-tools`, `lattice-messages` | `lattice-logger.tests` |
| `lattice-sysinfo` | Сбор информации о машине (CPU, память, GPU, сетевые интерфейсы) | `lattice-logger` | — |
| `lattice-test` | Фреймворк тестов (`TEST`, `REQUIRE`, `CHECK`, `lattice-test-main`) | `lattice-tools`, `lattice-logger` (`main`) | `lattice-test.tests` |
| `ltest-app` | Исполняемый запускатель тестов `ltest` (`xmake install-ltest`) | `lattice-test`, `lattice-logger` | `ltest.tests` |
| `lbm-runner` | Библиотека микробенчмарков (`BENCH_WORK`, фазы, профили) | `lattice-logger`, `lattice-sysinfo` | `lbm-runner.tests` |
| `lbm-history` | История бенчмарков в git, сравнение и поиск регрессий | `lbm-runner` | `lbm-history.tests` |
| `lbm-app` | Исполняемый инструмент `lbm` (`xmake install-lbm`) | `lbm-history` | — |
