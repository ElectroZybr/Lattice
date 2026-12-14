# Изменения

Правила — [Версии](docs/ru/Versioning.md). Пометки: **сломано**, **добавлено**, **исправлено**.

## Не выпущено

- **сломано** `Lattice::FileVariants` в `lattice-tools/FileVariants.hpp` больше не принимает `name` (имя задаёт узел дерева) и хранит индекс источников `setSources` / `choose` / `selectedPath`; добавлен заголовочный `Lattice::FileSet` в `lattice-tools/FileSet.hpp`.
- **добавлено** `Lattice::exportFileVariants` и `Lattice::exportFileSet` в `<Lattice/Composition.hpp>` (`kernel/FileExports.hpp`), а также `Exports::notifyDerived` для мгновенного уведомления производных параметров.
- **добавлено** Динамические прокси-экспорты (`NodeBuild::allowAliases()`, `addAlias`, `ExportsView::{allowsAliases,isAlias,addAlias,removeAlias}`, `ExportLink::boundArgs`) с поддержкой компонентных ссылок, переподключения в `maintain()` и частичного применения аргументов.
- **сломано** `PackageHost` публикует плоский `FileSet` `Packages/<id>` и агрегированный статус вместо дочерних узлов `Package:<id>`; `PackageManager::discover` оставляет пакеты выключенными по умолчанию до явного включения или `loadStartup`, а `Runtime` поддерживает смену `ServiceLaunch::Host` при переключении пакетов.
- **добавлено** Поле `Package::autoStart` (`true` по умолчанию, дублируется в `PackageManifest::autoStart`) — признак, поднимать ли корневую ветку пакета автоматически при загрузке.

## 2.0.0 — 2026-12-11

### Что менять у себя

- **Заголовочная граница и `.runtime()`**: `Composition.hpp` и `NodeViews.hpp` больше не включают внутренние заголовки; публичный `.runtime()` у `Ref`/`Slot` закрыт (для метаинфраструктуры подключайте `<Lattice/kernel/MetaAccess.hpp>`).
- **Удалённые примитивы ядра**: вместо `NodeKind::Binding`/`NodeFactory::binding`, `NodeContext::activeScopes_*`, `Exports::dump()`, `NodeBuild::children`/`collect`, `Selection<T>` и `MountBuild<T>` используйте `NodeConfigure::children`/`collect` и прямой `Ref<T>` из `NodeBuild::mount<T>()`.
- **Сообщения вместо логгера в ядре**: `Lattice` переведён на `lattice-messages` и больше не зависит от `lattice-logger`/`lattice-sysinfo`; подключение терминального логгера (`LogSystem::attachMessages`), разбор `--verbose` и вывод `SystemInfo::Output::print()` выполняются приложением.
- **Запуск `Runtime`**: удалены `StartupConfig.hpp` и `lattice.toml`; перейдите на 3-фазный `bootstrap(packageId)` и явный `ServiceLaunch::Host` в `ObjectBuild::service(...)`.
- **`ParamChange` и `ParamError`**: добавлены `ParamChange::Link`, `ParamChange::Follow`, `ParamChange::Range`, `ParamChange::Lock`, `ParamChange::Override` и `ParamError::Link` — обновите наблюдателей, которые считали всё кроме `Set` сбросом.
- **`TableType`**: сравнение идёт по имени и раскладке, добавлены `assign`, `read`, `write`.

### Изменения

- **добавлено** Заголовочные контракты `Lattice::Document`, `Lattice::DocumentIO` и `Lattice::FileVariants` в `libs/lattice-tools/` (`Document.hpp`, `FileVariants.hpp`) с тестами `Document_tests.cpp`.
- **сломано** Закрыт публичный доступ `.runtime()` у `Ref`/`Slot` (для метаинфраструктуры выделен `<Lattice/kernel/MetaAccess.hpp>`); заголовочная граница `Composition.hpp`/`NodeViews.hpp` очищена от внутренних заголовков (`ExportTypes.hpp`, `ExportsView.{hpp,cpp}`, `NodeViews.cpp`, тест `HeaderBoundary_tests.cpp`).
- **добавлено** `Table::columnUnit(index)` и `Table::stamp()` в контракте таблицы (`lattice-tools/TableAPI.hpp`), хранение единиц колонок и монотонного штампа изменений в `BasicTable` (`addColumn(name, unit)`, `setColumnUnit`), а также необязательное поле `unit` в действии `columns` из `exportTable`.
- **сломано** Удалены дублирующие и неиспользуемые примитивы ядра: `NodeKind::Binding` и `NodeFactory::binding`, глобальные overlay-области `NodeContext::activeScopes_` (`activate`/`deactivate`/`isActive`/`active`/`activeScopes`), `Exports::dump()` (убрана зависимость `Exports.hpp` от `TreeFormatter.hpp`), снимки сборки `NodeBuild::children`/`collect` и `Selection<T>` (для наборов используется `NodeConfigure::children`/`collect`), а также обёртка `MountBuild<T>` (`NodeBuild::mount<T>()` теперь напрямую возвращает `Ref<T>`).

- **добавлено** Заголовочный `Lattice::Revision` и `ParamBuild::watch()` для отслеживания фоновых изменений параметров в `maintain()` без доступа к `Exports`; перегрузки `ObjectBuild::param` и `NodeBuild::param` для read-only/вычисляемых параметров с геттером, сеттером, вариантами и поддержкой `executeOn`.
- **добавлено** `NodeBuild::candidatesFrom<T>(source)` для заимствования кандидатов Context из другой ветки; `NodeConfigure::name()`, `path()`, `candidates<T>()`, `candidateNodes<T>()`; `Collection<API>` (`NodeBuild::collection` / `addCollection`) для динамических `0..N` детей ветки; дополнительные методы `ExportsView`, `TreeView`, `MutationsView`.
- **исправлено** Инварианты и UAF ядра: стабильное хранение `Exports::actions_` (`std::deque`) и копирование callback в `ResolvedExport::invoke`, убрано удержание ссылок `exports_` в `Exports::connect` и `ParamBuild::follows`, `ParamBuild` сделан move-only, `Choices` очищает choice-параметры при удалении узла (`onNodeRemoved`) и не удерживает `SlotPoint*` через `factory.choice`, `destroyBranch` снимает экспорты и таргеты до `onRetire` и деструкторов, `collectRetired` безопасно перезапускается при изменении очереди из `readyToDestroy`, `NodeFactory::choice` и `PackageManager::unload` учитывают внешних потребителей и готовность детей слота, `clearContents` бросает исключение при вызове из собственного `onMaintain`, `NodeContext::notifyChanges` проверяет живость каждого наблюдателя перед вызовом, ошибки неоднозначности перечисляют кандидатов.
- **добавлено** Отдельная цель тестов `lattice-tools.tests` (чистые тесты `lattice-tools` вынесены из корневого `tests/`) и `libs/README.md`.

- **добавлено** Библиотека `lattice-messages` (`Lattice::Message`, `Lattice::MessageFilter`, `Lattice::MessageLevelMask`, `Lattice::MessageKindMask`, `Lattice::MessageSubscription`, `Lattice::MessageScope`): потокобезопасная шина структурных сообщений с битовой фильтрацией подписок и пропуском форматирования без подписчиков нужного `(level, kind)`, поддержкой исключений (`ExceptionBase`/`std::exception`) и вложенных операций без зависимости от runtime и терминала.
- **добавлено** `lattice-logger` подписывается на `lattice-messages` (`LogSystem::attachMessages`/`detachMessages`/`isMessagesAttached`, `LogMessagesAttachment`) и пересылает вызовы `Logger::*` в шину без дублирования.
- **сломано** Ядро `Lattice` переведено на `lattice-messages` и больше не зависит от `lattice-logger` и `lattice-sysinfo`; подключение терминального логгера, `--verbose` и вывод `SystemInfo::Output::print()` выполняются приложением.

- **сломано** Удалены `StartupConfig.hpp` и `lattice.toml`: `Runtime` перешёл на 3-фазный bootstrap-запуск (`bootstrap(packageId)` / `--boot`, `--boot-arg`, `--set <path>=<value>`), выбор единственного `Host`-сервиса идёт из `ServiceLaunch::Host` в `ObjectBuild::service(..., launch)`, при `>1` host-сервисе запуск завершается с ошибкой.
- **добавлено** `ParamChange::Override`, `Exports::overrideValue` и `Exports::follow(from, to, name)` для временных переопределений запуска без записи в слой пользователя и историю мутаций; `PackageManager::loadStartup` и `PackageManager::configureCandidate` для выборочной загрузки пакетов на старте.
- **исправлено** `PackageHost` публикует `Packages/Package:<id>/enabled` обычным параметром вместо `accessor`, чтобы переопределения активности пакетов сохранялись в конфигурации.
- **добавлено** Интернированные единицы измерения экспортов: `ParamBuild::unit(std::string_view | uint16_t)`, `Exports::internUnit`/`unitSymbol`/`unitCount`/`unit`/`setUnit`, `ExportsView::unit`/`unitSymbol`, `ParamRules::unit`.
- **добавлено** Мягкий замок экспортов: `Export::locked`, `ParamBuild::locked()`, `Exports::lock`/`setLocked`/`locked`, `ExportsView::locked`/`setLocked`, `ParamRules::locked`, `ParamChange::Lock`.
- **добавлено** `Lattice::BinaryColumnType` и виртуальный `Table::readBinaryWindow(first, count, out, stamp)` для неблокирующего бинарного чтения окна таблицы со штампом изменений.
- **добавлено** Виртуальные `Table::columnReadable`, `Table::columnEditable`, `Table::cell`, `Table::readRows(first, count)` для пакетного чтения не-плоских таблиц и перегрузка `exportTable(owner, std::shared_ptr<Table>)` для адаптеров над внешним объектом.
- **добавлено** Ячейки таблицы как значения: `CellTraits<T>` (стандартные типы в ядре, свои — рядом с типом), `Table::cell`/`Table::set`, действия `columns`, `rows(first, count)` и `set(row, column, value)` в `exportTable` (при наличии подписчика `Mutations` публикует `TableCellMutation` на потоке вызывающего); аргумент действия типа `Value` принимает любое значение.
- **исправлено** `Table::writeElement` по умолчанию присваивает ячейку её типом (`TableType::assign`), а не копирует байты: `BasicTable` со строковыми колонками пишется через `Table::write` корректно.
- **сломано** `TableType` сравнивается по имени и раскладке, а не всеми полями; в нём появились `assign`, `read`, `write`.

- **добавлено** Хук мутаций ядра (`Mutations`, `MutationsView`, `NodeBuild::mutations()`): события `ParamMutation` (со снимками `before`/`after` для явных записей, ссылок, диапазонов, `Focus` и `Slot`), `TreeMoveMutation` из `Builder::move`, `CustomMutation`, границы транзакций `GroupScope` (`commit`/`cancel`) и `SuppressScope` — при отсутствии подписчика горячий путь записи не читает прежнее состояние.
- **добавлено** Пакетный менеджер ядра (`PackageManager`, `PackagesView`, `PackageHost`): метаданные `description`, `author`, `license`, `homepage` в `Lattice::Package` и `package.toml`, поддержка data-only пакетов и `enabled = false` без открытия `.so`, горячая загрузка и выгрузка пакетов (`enable`, `unload`, `finishUnloads` в `NodeOps::maintain()` с удалением из `Blueprints`, очисткой слотов и `dlclose`), `NodeBuild::packages()` и системный узел `Packages` с дочерними `Package:<id>` (обычный параметр `enabled` для стандартных слоёв конфигурации).

- **добавлено** `Builder::move` переносит активную ветку в том же дереве с сохранением её объекта, экспортов и детей. Третий аргумент позволяет вставить ветку перед ребёнком нового родителя или переместить её внутри прежнего.

- **добавлено** `ExportsView` меняет и сбрасывает объявленный диапазон числового параметра, при необходимости вместе со значением. `rules()` возвращает действующий диапазон, наблюдатели получают `ParamChange::Range`.

- **исправлено** Путь ссылки экспорта принимает сегменты, как их показывает дерево: тип безымянного узла (корень пакета — `&/Theme/palette/acc`) и `Тип:имя`. Раньше сравнивались только имена, и ссылка в корень пакета не находилась. Пути кандидатов неоднозначного имени — в той же записи.
- **добавлено** `lattice-tools/Color.hpp`: `parseHexColor` (`#rrggbb`, `#rrggbbaa`), `hexColor`, `Rgb` — цвет параметра: `glm::vec3` в памяти, `"#rrggbb"` через `ParamAdapter`, текст разбирается только при записи. `parseTextStyle` разбирает цвет им же.
- **добавлено** Ссылки экспортов: параметр берёт значение другого (`scene = &bg`), действие переадресует вызов —
  `Exports::link`/`unlink`/`link(id)`, `ExportsView::link(id, name)`, `ParamBuild::follows(name)`; `ExportsView::set`
  разбирает `&имя` и `\&`. `TextTheme::define(name, follows)` — стиль, который по умолчанию берёт другой (`scene` → `bg`):
  `Entry::follows` для того, кто выставляет палитру параметрами. Запись и вызов без ссылок не медленнее: `SetDirect` −5%, `SetSetter` −7%, `Invoke` ±1%.
- **сломано** `ParamChange` — новые `Link` и `Follow`; наблюдатель, считавший всё кроме `Set` сбросом, должен их
  различать. `ParamError::Link` — новый код отказа.
- **добавлено** `TextTheme::defaults()`: общая палитра консоли и графических интерфейсов — стили `bg`
  (`#1b1b1f`) и `acc` (`#42b883`); `err` — `#e35d5d` вместо `#da6a6a`. `TextTheme::define(name, style)` — модуль
  добавляет в палитру свои цвета при загрузке своей библиотеки, первое определение имени остаётся.
- **добавлено** `NodeBuild::candidates<T>()`: каждый ребёнок ветки, дающий `T`, — из `compose`, из каталога или
  появившийся позже — кандидат роли `T` в её scope; фокусы ниже выбирают среди них, другие ветки их не видят
  (камеры одной сцены для её вьюпортов).
- **исправлено** Runtime больше не ищет бенчи в несуществующем каталоге `Lattice`: при старте не было нужды в ошибке DLLoader.
- **исправлено** `lattice-sysinfo`: версия в сводке — версия программы (`setProgramVersion`), а не библиотеки; значения
  в сводке — одним цветом, `format` принимает тему.
- **добавлено** `lattice-sysinfo`: у GPU идентификаторы PCI и линк PCIe (`GpuInfo::pcie`), сетевые интерфейсы
  (`MachineInfo::networks`, `collectNetworks`), `localAddressTo` — локальный адрес, с которого система пошлёт на этот.
- **добавлено** `ParamBuild::awaits()`: параметр с вариантами ждёт ответа и попадает в
  `pending()` вместе с ветками, ждущими выбора, до первой принятой записи.
- **добавлено** Рецепты `packages/` берут ветку или коммит из git, кроме архива релиза.
- **исправлено** Рецепты собирают пакет вне распакованного архива: вложенный xmake не
  цепляется к корневому `xmake.lua` и не зависает; без своего `xmake.lua` — ошибка сразу.
- **исправлено** У `lattice` — rpath к своей `lib`: потребитель запускается без `xmake run`.

## 1.0.0 — 2026-10-31

Первый релиз: ядро композиции, библиотеки `libs/`, CI на Linux, Windows и macOS.
