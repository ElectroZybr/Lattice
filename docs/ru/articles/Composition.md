# Композиция, Context и пересборка

## Назначение

`compose(NodeBuild root)` описывает создание подветки, а не устройство предметных
классов. В одном `compose.cpp` могут находиться локальные функции сборки.
Пакет экспортирует одну точку входа `extern "C" void compose(NodeBuild)`.

```cpp
extern "C" void compose(NodeBuild root) {
    auto cpu = root.emplaceShared<Device>("cpu", "cpu");
    auto gpu = root.emplaceShared<Device>("gpu", "gpu");
    root.focus<Device>(cpu.ref());

    auto slow = root.branch("slow");
    composeRun(slow);
    auto fast = root.branch("fast");
    fast.focus<Device>(gpu.ref());
    composeRun(fast);
}
```

Локальные функции сборки принимают `NodeBuild&`: `void composeRun(NodeBuild& run)`.
Они используют builder на время вызова и не забирают его, поэтому `std::move` не нужен.

`Device` — обычный класс. Общие объекты создаются раньше потребителей. Типы и
публичные API регистрируются в месте `emplace`, без отдельного списка регистрации.
`emplace<Implementation, API>` явно открывает C++ базовый интерфейс для runtime.

## Метаданные пакета

Описание пакета объявляется в том же `compose.cpp`, типизированно:

```cpp
extern "C" constinit const Lattice::Package lattice_package{
    .id = "Shell",
    .version = {1, 0, 0},
    .dependencies = {{.id = "Actions", .min = {1, 0, 0}}, {.id = "Graphics"}},
};
```

`PackageManager` открывает библиотеки пакета (в каталоге пакета или на уровень ниже),
читает `lattice_package` и упорядочивает регистрацию по зависимостям. Библиотека без
метаданных пропускается. `kernelApi` по умолчанию — версия заголовков, с которыми
собран пакет. Метаданные — константные данные: каждый пакет экспортирует один и тот же
символ, и динамическая инициализация шла бы через символ ранее загруженного пакета.

Другой пакет вкладывается дочерней веткой: `root.compose("Graphics", "render")`.

## Context: кандидаты и выбор

Кандидаты — доступные для роли объекты. `emplaceShared` публикует их в Context.
Focus — отдельный явный target. Один кандидат без target разрешается автоматически;
несколько дают Ambiguous, отсутствие кандидатов — Missing. Произвольный первый
кандидат не выбирается.

`branch.focus<T>()` создаёт или использует scope именно этой ветки. Пустой scope
наследует родительские решения. Локальный target перекрывает родительский для
этой ветки и потомков, не меняя соседей.

```cpp
fast.focus<Device>(gpu.ref());                 // выбрать локальный target
fast.focus<Device>().reset();                  // убрать локальный target
```

`reset` не удаляет кандидатов. Возобновляется обычное разрешение: родительский
выбор, единственный кандидат либо ошибка неоднозначности.

Единственный кандидат закрепляется при первой нужде (`Focus`, `mount`, `require`
общего объекта, `focus` в `configure`): он становится target своего scope, и
появившийся позже второй кандидат выбор не меняет. Уход закреплённого кандидата
освобождает выбор. Неявное закрепление не уведомляет наблюдателей и не сохраняется
в конфигурацию.

Выбор роли открыт инструментам параметром на узле-владельце scope:
`device = gpu ∈ {cpu, gpu}`. Параметр ничего не хранит — чтение, запись (`set` или
`reset` для пустого значения) и варианты идут в Context. Он появляется у точки фокуса
(`focus<T>()`, `focus<T>(ref)` в композиции) и у scope ветки, где у роли два кандидата и
больше. Общие объекты (`emplaceShared`) — кандидаты корня, и там параметр сам не
заводится: глобальный выбор, который никто не делает, был бы шумом. Он появляется при
первом обращении к неоднозначной роли без фокуса (`ChoiceRequired`). Имя — короткое имя типа с маленькой буквы (`Graphics::Device` → `device`),
при занятом имени — `deviceFocus`; вариант — имя экземпляра, при совпадении
`Type:name`. В CLI выбор фиксируется командой `device gpu`. Кандидатные наборы и
явные targets наследуются ядром отдельно; правила реализованы в `NodeContext`.

**Кандидаты из детей ветки.** `branch.candidates<T>()` делает кандидатами роли `T` в scope ветки всех её детей,
дающих `T`: созданных в `compose`, собранных из каталога (они иначе — части, а не кандидаты) и появившихся позже.
Фокусы ниже по дереву выбирают среди них, соседние ветки их не видят; со вторым кандидатом у ветки появляется
параметр выбора.

```cpp
scene.candidates<Camera>();               // камеры сцены — из compose и из конфигурации
scene.emplace<Camera>("front");
viewport.focus<Camera>();                 // вьюпорт под сценой выбирает среди её камер
```

**Заимствование кандидатов из другой ветки.** Если потребитель живёт в другой ветке дерева
(например, вьюпорт под `Shell` или панелью UI, а не под `Scene`), `candidatesFrom<T>(source)`
делает кандидатов роли `T` из `source` видимыми для фокусов внутри этой ветки:

```cpp
auto scene = viewport.mount<Scene>();
viewport.candidatesFrom<Camera>(scene);
viewport.focus<Camera>();                 // выбирает среди камер смонтированной сцены
```

`branch.focus<T>(ref)` выбирает существующий экземпляр (`NodeId`) для контекстной роли.
Слот выбирает реализацию API. В композиции объявляется только он сам —
`root.addSlot<Renderer>("renderer")`; варианты — реализации `Renderer`, которые пакеты
объявляют в `lattice_package.implementations`:

```cpp
auto composeHardware(NodeBuild& slot) {               // объект — на самом слоте
    return slot.construct<HardwareRenderer, Renderer>(slot.require<Palette>("palette"));
}
constinit const Lattice::Implementation implementations[] = {
    Lattice::implementation<Renderer, composeHardware>("Hardware"),   // Render::Hardware
};
extern "C" constinit const Lattice::Package lattice_package{
    .id = "Render", .version = {1, 0, 0}, .implementations = implementations,
};
```

Новый слот пуст. Единственная реализация API заполняет его при первой нужде:
`slot.ref()`, `require`, `mount`, `focus.ref()`, конец композиции (`Builder`), `maintain`. Несколько реализаций — слот ждёт
явного выбора: `slot.select("Hardware")`, параметр выбора `renderer` на родителе слота
(`renderer Hardware` в CLI, конфигурация). Догруженный позже пакет с ещё одной
реализацией заполненный слот не меняет. Замена работающей реализации — retirement
старой и сборка новой: `select` возвращает `false`, пока старая уходит, а `maintain`
доводит замену сам.

**Невыбранное требует выбора лениво.** Пока к пустому слоту или неоднозначной роли
никто не обратился, это не ошибка. Обращение (`slot.ref()`, `require` слота, `mount`,
`focus.ref()`) бросает `ChoiceRequired`: чей параметр, как называется, из чего выбирать.
Самая внешняя композиция ветки его перехватывает: ветка остаётся пустым узлом и ждёт
(`ExportsView::pending()`). Выбор внутри ветки получает заместитель на её узле с
относительным именем (`renderer`, `view.renderer`); выбор снаружи (`device` корня) —
пишется в свой параметр. После записи `maintain` собирает ветку заново, а выбор,
сделанный в заместитель, становится записью в настоящий параметр слота или фокуса.

**Вопрос объекта — тот же выбор.** Параметр с вариантами и `awaits()` ждёт ответа:
`ExportsView::pending()` перечисляет его вместе с ветками, пока в него не записано принятое
значение. Отвечает любой интерфейс записью параметра — CLI тем же меню, GUI, конфигурация;
отказанная запись вопрос не снимает.

```cpp
request.param("answer", request->answer).choices({"reject", "once", "trust"}).awaits();
```

Контракт замены и пример —
[Slot и композиции реализаций](../../../examples/slot/README.md).
Это разные операции. `branch.focus<T>(ref)` принимает handle существующего кандидата. Проверяются runtime,
поколение NodeId, доступность объекта, совместимость с API и принадлежность к
видимому набору кандидатов. Нельзя выбрать retiring объект или объект другого runtime.
Выбор сам по себе не создаёт владение и не регистрирует зависимости потребителя.

## Focus, mount и снимки

```cpp
auto selected = run.focus<Device>();
auto device = run.mount<Device>();
auto renderer = run.emplace<Renderer>("renderer", device);
```

`Focus<T>` — копируемый runtime handle решения. Его `get()` отражает последующие
изменения Context. `ref()` разрешает текущий объект в снимок `Ref<T>` и сообщает
ошибку при Missing/Ambiguous. Handle scope перестаёт быть валиден после удаления
ветки, даже если её NodeId затем используется повторно.

`mount` разрешает shared-объект, сохраняет зависимость ветки и возвращает `Ref<T>`.
Передача этого `Ref<T>` в `emplace` дополнительно связывает сам создаваемый объект
с поставщиком. Изменение Focus не меняет полученные раньше `Ref` и обычные C++ ссылки.

| Значение | После изменения Context/дерева |
| --- | --- |
| `Focus<T>` | Разрешает текущий выбор |
| `Ref<T>` / ссылка конструктора | Продолжает обозначать прежний экземпляр |
| `find<T>()` | Снимок найденного объекта или отсутствия |

Запросы не создают недостающих объектов. Зависимости снимков записываются при
передаче в `emplace`, у потребителя, и живут вместе с ним. Удаление поставщика
включает зависимых потребителей в retirement.

## configure: связывание с текущим деревом

Пакет может экспортировать рядом с `compose` необязательную функцию
`extern "C" void configure(NodeConfigure root)`; реализация слота передаёт её вторым
аргументом `implementation<API, Compose>(name, configure)`. Runtime вызывает её сразу после `compose` и затем лениво в
`maintain`, если:

* в поддереве ветки создан узел (или построен его объект) либо узел ушёл в retire /
  удалён;
* ушёл объект, найденный через `find`/`require`/`focus`/`owner`;
* изменилась роль Context, которую он прочитал через `focus`/`focusId`. Изменения других
  ролей его не будят: состав дерева и выбор в Context учитываются раздельно.

`NodeConfigure` только читает дерево (`self`, `name`, `path`, `children`, `collect`, `childNodes`,
`collectNodes`, `candidates`, `candidateNodes`, `find`, `require`, `focus`, `owner`) и не создаёт узлы. Возвращаются
только активные построенные объекты. `candidates<T>()` и `candidateNodes<T>()` возвращают всех
видимых кандидатов роли в Context (не закрепляя единственного кандидата) и будят `configure` при
появлении или уходе кандидатов. Результаты не записываются как зависимости:
уход найденного объекта переконфигурирует потребителя, а не завершает его.

`maintain` вызывает `configure` до удаления retiring-узлов, а удаление вне `maintain`
(замена слота, откат) переконфигурирует сразу — объекты не держат удалённый узел.
Неоднозначный `focus` — ошибка, как и в `compose`.

### Перенос ветки

Управляющий код может вызвать `nodes.builder.move(panel, group)` в потоке, которому принадлежит дерево.
Ветка получает новый путь, сохраняя ID, поколение, объект, экспорты и детей. Runtime помечает прежнего
родителя, новую ветку владения и перемещённые узлы для повторного `configure`. Зависимости из
конструктора сохраняются. Цикл, конфликт имени, перенос корня, слота, привязки или кандидата родительского
Context отклоняются до изменения дерева.

Для управления порядком передай непосредственного ребёнка нового родителя третьим аргументом.
Внутри одной ветки меняется позиция среди детей, включая порядок обхода дерева и стадий конвейера.

```cpp
nodes.builder.move(second, group, first);
nodes.builder.move(first, group, Lattice::InvalidNodeId); // в конец группы
```

## Конвейеры

Последовательность работы (шаг симуляции, кадр) — дерево узлов `PipelineAPI`
(`Lattice/kernel/PipelineAPI.hpp`, только заголовок). `Pipeline` выполняет детей своего
узла по порядку дерева; сам он тоже `PipelineAPI`, поэтому группы вкладываются.
`CallStage<T>` делает стадией метод обычного объекта — реализация о конвейере не знает.

```cpp
extern "C" void compose(NodeBuild root) {
    auto integrator = root.emplace<Verlet>("integrator", atoms);
    root.emplace<Lattice::CallStage<Verlet>, Lattice::PipelineAPI>("predict", integrator, &Verlet::predict);
    auto forces = root.branch("forces");
    forces.emplace<Lattice::CallStage<Walls>, Lattice::PipelineAPI>("walls", walls, &Walls::addForces);
    forces.construct<Lattice::Pipeline, Lattice::PipelineAPI>();
    root.emplace<Lattice::CallStage<Verlet>, Lattice::PipelineAPI>("correct", integrator, &Verlet::correct);
    root.construct<Lattice::Pipeline, Lattice::PipelineAPI>();
}

extern "C" void configure(NodeConfigure root) {
    Lattice::configurePipelines(root);
}
```

* Порядок стадий — порядок детей: композиция создаёт их в нужном порядке. Новый узел
  встаёт в конец после `maintain`, retire стадии убирает её до удаления.
* `setStages` ждёт конца текущего `run()`: конвейер может выполняться в потоке сервиса.

## Поток исполнения экспортов

Состояние объекта, которым владеет другой поток (симуляция в своём сервисе), нельзя
читать и писать из потоков потребителей экспортов (CLI, роутер, сериализатор). Поток
назначается один раз, до экспортов объекта:

```cpp
auto commands = root.emplace<Tasks::Queue>("commands");
auto verlet = root.emplace<Verlet, IntegratorAPI>("integrator", atoms);
verlet.executeOn(commands);
verlet.param("dt", &Verlet::dt);          // обычный параметр
```

Дальше чтение, запись и вызов экспортов объекта — включая таблицы (`exportTable`) —
идут в поток-владелец. Чтение, вызов и свой сеттер параметра — через `commands->call(work)`:
работа выполняется там, вызывающий ждёт её. Простая запись проверяется (тип, правила) в
потоке вызывающего и передаётся через `commands->post(work)` без ожидания, если у очереди
есть `post`: результат уже известен, а очередь сохраняет порядок, так что следующее чтение,
вызов и сохранение видят новое значение. Отложенные записи доходят до объекта до его
уничтожения (`Exports::settle`). Объект зависит от узла очереди. `executeOn` после
экспортов объекта — ошибка; параметры выбора, которые ядро ставит на узел само, не в
счёт — они идут в свой источник. Очередь — `ObjectBuild` или `Ref` (`slot.require<Queue>`).

## Ребёнок из реализации каталога

`Builder::add(parent, implementation, name)` собирает реализацию из `lattice_package.implementations`
обычным ребёнком: узел — объект реализации под её API (как на слоте). Тип узла — API, как у
`emplace<API>` в `compose`, а реализация — его выбор (`TreeNodeInfo::implementation`): в
дереве, в путях `Тип:имя` и в проверке занятого имени такой узел не отличается от созданного в
`compose`, когда бы он ни был собран. Такие дети одного типа — части (свет сцены), а не
кандидаты выбора Context. Так конфигурация создаёт детей той же функцией сборки, что и код пакета.

```cpp
// Lamp — API реализации и сам объект
root.emplace<Lamp>("desk");                                         // в compose
root.compose("Room::Lamp", "hall");                                 // в compose — реализацией
runtime.builder.add(root.id(), blueprints.resolve("Room::Lamp"), "floor"); // в любое время
// tree: Lamp::desk, Lamp::hall, Lamp::floor; второе "desk" из реализации — отказ: имя занято
```

## Динамические коллекции ветки: Collection

Если ветке нужно `0..N` динамических дочерних узлов одного API (`History::Stack`, каналы,
вложенные элементы), используется `Collection<API>` — аналог `Slot<API>` для нескольких
экземпляров строго внутри своей ветки:

```cpp
auto stacks = root.addCollection<Stack>("stacks"); // или root.collection<Stack>()
stacks.add("main");                                // при 1 реализации или composable-типе
stacks.add("scene", "History::Stack");             // при нескольких реализациях — имя обязательно
stacks.remove("main");                             // удаляет только своего активного ребёнка
```

В паре с `candidates<API>()` и `configure` объекты появляются в коллекции без ручных списков и без доступа к `Builder`.

## Пересборка: явная последовательность

Чтобы применить новый выбор к уже работающей композиции:

1. Из внешнего события изменить Context в сохраняемом родительском scope.
2. Запросить удаление старой ветки через `Builder::del`.
3. Дождаться фактического удаления: `maintain` / `collectRetired` опрашивают readiness.
4. Вызвать `Builder::add` с прежним composition blueprint и именем экземпляра.
5. Новая композиция разрешит новый Context и получит новые снимки.

```cpp
// Код внешнего управляющего слоя; parentId принадлежит сохраняемой ветке.
NodeBuild{parentId, nodes}.focus<Device>(nextDevice);
nodes.builder.del(parentId, oldBranchId);

// На последующих итерациях внешнего цикла:
nodes.ops.maintain();
if (!nodes.registry.get(oldBranchId)) {
    auto replacement = nodes.builder.add(parentId, consumerBlueprint, "consumer");
    // Сохранить replacement и завершить операцию пересборки.
}
```

Управляющий слой должен отслеживать конкретный экземпляр, а не продолжать
использовать старые handles после удаления. Новая ветка может получить прежний
NodeId, но её поколение и объекты будут другими.

`del` лишь начинает retirement. Пока старый экземпляр ещё жив, `add` той же
идентичности отклоняется. Не надо блокировать runtime ожиданием readiness:
продолжайте обслуживать внешний цикл и завершите шаг позже.

Смена Focus не вызывает автоматическую пересборку и не меняет уже внедрённые
аргументы.

Реакция на смену Context — подписка в композиции: `focus.onChange(owner, callback)`.
Ядро помечает изменённые роли (`set`, `reset`, кандидаты, удаление целей) и вызывает
наблюдателей лениво, в `maintain`, по одному разу на роль; подписка живёт, пока жив
`owner`. В runtime `focus.set(ref)` выбирает объект: видимого кандидата или объект из
поддерева владельца фокуса. Политики отслеживания изменений остаются во
внешнем управляющем слое; отдельного DI-менеджера или планировщика здесь нет.

Ошибка нового `add` откатывает новую частично построенную ветку. Уже удалённая
старая ветка не восстанавливается. Транзакционной замены работающих веток нет.
Если локальная ветка собиралась обычной функцией через `branch()`, управляющий
код после удаления снова вызывает эту функцию и заново задаёт её локальные выборы.
Выбор, который должен пережить замену, хранится в родительском scope.

## Экспорты и lifecycle

```cpp
integrator.param("dt", &Integrator::dt);
simulation.action("step", &Simulation::step);
worker.onRetire(&Worker::requestStop);
worker.readyToDestroy(&Worker::stopped);
```

Экспорт принадлежит самому объекту: `(NodeId owner, name)`. Callback остановки
вызывается один раз; readiness удерживает retirement-набор до завершения работ.
Обычные деструкторы освобождают ресурсы. Подробности и ограничения builders — в
[документации примера](../../../examples/composition/README.md).

## Сервисы

Долгий цикл объявляется в композиции, реализация не наследует `ServiceAPI`:

```cpp
auto loop = root.emplace<SimulationLoop>("loop", simulation);
loop.service(&SimulationLoop::run, &SimulationLoop::requestStop); // Worker по умолчанию
loop.service(&UiLoop::run, &UiLoop::requestStop, ServiceLaunch::Host); // главный поток
```

`run` принимает `T&` или `(T&, const std::function<void()>& idle)`; `stop` — `T&`.
Сервисная роль хранится в lifecycle самого объекта, без дополнительного узла.
Режим worker/host задаётся при объявлении сервисом (`ServiceLaunch::Worker` или `ServiceLaunch::Host`):
`idle` в host-режиме вызывает `maintain`, в worker-режиме ничего не делает.
В дереве допускается не более одного `Host`-сервиса (несколько — ошибка запуска). Retirement вызывает `stop` и ждёт выхода из `run`.

## Статус узла

Работа, которая идёт сама по себе — сервис, устройство, удалённая нода, — показывает своё
состояние живости. Это метаданные узла, а не экспорт: инструменты читают их без очереди
владельца, поэтому зависший или упавший поток всё равно виден.

```cpp
struct Link {                       // обычный класс: Status — заголовочный контракт
    Lattice::Status status;
    void lost() { status.set(Lattice::Status::State::Lost, "silent"); }
    void pong(std::chrono::nanoseconds rtt) { status.touch(rtt); }   // признак жизни и задержка
};

auto link = root.emplace<Link>("link");
link.status(link->status);          // узел показывает статус объекта
```

- **Состояния:** `Ready`, `Connecting`, `Stalled`, `Lost`, `Failed`, `Left`, `Offline` (нет на связи сейчас: не достучались или ждём, пока придёт). `set` меняет
  состояние и причину, `touch` — признак жизни и необязательная задержка; `Stalled` после
  `touch` снова `Ready`. Писать можно из любого потока.
- **Сервис показывает свой статус сам**, если объект не объявил свой: `Ready`, пока `run`
  работает; `Failed` с текстом, если `run` бросил, — завершается сервис, а не процесс; `Left`
  после штатного выхода. Каждый `idle` — признак жизни: сервис, который до него доходил и
  перестал дольше порога (`NodeOps::setStallTimeout`, по умолчанию 2 с), — `Stalled`.
- **Чтение — `StatusView`** (`root.statuses()`), отдельно от структуры дерева в `TreeView`:
  `status(id)` — снимок или ничего, если узел статуса не показывает. Как статус выглядит
  (точка, цвет, подпись), решает инструмент; метки `[service]` нет — сервис виден статусом.
- **Наблюдатели:** `StatusView::observe(callback)` вызывается в `maintain` один раз на смену
  состояния или причины, а не на каждый `touch`.

## Экспорты объекта

```cpp
terminal.param("prompt", terminal->style().prompt);     // значение внутри объекта
counter.param("doubled", &Counter::doubled);            // вычисляемый read-only (locked)
counter.param("mode", &Counter::getMode, &Counter::setMode, &Counter::modeOptions);
counter.param("steps", &Counter::steps).watch(counter->revision); // фоновые обновления для maintain
cli.globalAction("cd", &CLI::changeDirectory, {"path"}); // void(ActionContext&, std::string)
Lattice::exportTable(atoms);                            // view, addRow, columns, rows, set для Table
Lattice::exportTable(owner, adapter);                   // те же действия через адаптер std::shared_ptr<Table>
Lattice::exportFileVariants(style);                     // selected (choices) и read-only path для FileVariants
Lattice::exportFileSet(snippets);                       // bool-флажки на файл и read-only paths для FileSet
```

Вычисляемые параметры (`param(name, getter[, setter[, options]])`) работают и на `ObjectBuild`, и на `NodeBuild`, автоматически уважают `executeOn` объекта и возвращают обычный `ParamBuild` (для `.unit()`, `.locked()`, `.follows()`, `.watch()`).
Для фоновых счётчиков и вычисляемых параметров реализация может встроить заголовочный `Lattice::Revision` (без runtime) и вызывать `bump()` — в `maintain()` ядро само заметит изменение через `.watch(...)` и уведомит наблюдателей (`ParamChange::Follow`) и последователей без прямого доступа к `Exports`.
Для файловых наборов в композиции используют `Lattice::exportFileVariants` (одиночный выбор `FileVariants` → `selected`, `path`) и `Lattice::exportFileSet` (множественный выбор `FileSet` → `paths` и синхронизированные `bool`-параметры на каждый источник): при обновлении источников через `setSources` экспорты добавляются и снимаются автоматически.

Метод может принимать `ActionContext&` первым параметром: остальные параметры становятся
аргументами действия. У каждого аргумента обязательное имя — последний параметр (`{"path"}`),
по одному на аргумент, число проверяет компилятор. Инструменты показывают имена, не типы. `globalAction` виден из корня runtime, но принадлежит объекту и
снимается при его retirement. `Table` — обычный контракт: сам ничего не регистрирует.
Аргумент типа `Value` принимает любое значение: его форма в `argumentTypes` — пустой `Value{}`,
потребитель передаёт то, что разобрал сам (CLI — по виду текста, Wgui — по форме ячейки).

### Ячейки таблицы как значения

Ячейка читается и пишется значением без знания её C++-типа: `Table::cell(column, row)` и
`Table::set(column, row, value)`. Перевод задаёт `CellTraits<T>`: в ядре — для `bool`, целых
(с проверкой диапазона), `float`/`double`, `std::string`, `std::array<char, N>` (текст) и
`glm::vec2/3/4` (вектор или массив чисел). Свой тип объявляет перевод рядом с собой, до первого
`tableType<T>()`: тип колонки запоминает его при создании. Колонка без перевода остаётся
байтами, `cell`/`set` её отклоняют.

```cpp
template<>
struct Lattice::CellTraits<Data::Color> {          // рядом с Data::Color
    static Value toValue(const Data::Color&);      // "#rrggbb"
    static Data::Color fromValue(const Value&);    // исключение с понятным текстом
};

table.set(table.findColumn("color").value(), 2, Value{"#ff8800"}); // через write(): проверки таблицы те же
```

`exportTable` даёт потребителю окно таблицы значениями (через виртуальные `columnReadable`, `columnEditable`, `cell`, `readRows`, так что работают и не-плоские таблицы с отложенным/пакетным чтением); действия выполняются там, где экспорты объекта (`executeOn`):

| Действие | Результат |
| --- | --- |
| `columns` | `[{name, type, readable, editable, unit?}]` (`unit` присутствует, когда `Table::columnUnit(index)` не пуст) |
| `rows(first, count)` | `{total, rows: [[ячейка…]…]}`, ячейка без перевода — пустой `Value{}` |
| `set(row, column, value)` | ячейка из значения (`Table::set`); при наличии подписчика `Mutations` публикует `TableCellMutation` на потоке вызывающего |

Потоковый потребитель с `ActionView` может дополнительно вызывать `Table::readBinaryWindow(first, count, out, stamp)` (формат колонок `BinaryColumnType` с 8-байтным выравниванием); по умолчанию возвращает `false`, адаптеры переопределяют при поддержке неблокирующего бинарного снимка. Неблокирующий наблюдатель таблицы также может опрашивать `Table::stamp()` (`0` означает, что таблица не ведёт штамп снимка) и `Table::columnUnit(index)` (для `BasicTable` единица задаётся в `addColumn<T>(name, unit)` или `setColumnUnit`).

## Правила и свой сеттер параметра

`param(...)` возвращает `ParamBuild` (приводится к `ExportId`): к нему добавляются правила.
Своему сеттеру передаётся значение, прошедшее тип и правила; он применяет его или
отказывает с подробностями:

```cpp
integrator.param("dt", &Verlet::dt).range(1e-6, 0.1);                 // концы входят, NaN — нет
mesh.param("display", &MeshObject::display).choices({"shaded", "wireframe"});
label.param("name", &Label::name).maxLength(64);
space.param("shape", &Domain::text, [](Domain& domain, const std::string& text) -> Lattice::ParamResult {
    auto shape = Boundaries::parseShape(text);
    if (!shape)
        return Lattice::reject(Lattice::ParamError::Invalid, shape.error().message,
                               shape.error().begin, shape.error().end, shape.error().expected);
    domain.setShape(std::move(*shape), text);
    return {};
});
```

* Запись: тип → правила → сеттер или присваивание → уведомление. Любой путь записи, включая
  сырой `ResolvedExport::set`, проходит проверку; отказ не меняет поле и не уведомляет.
* `ParamResult` — один указатель: при успехе ничего не создаётся. Отказ `ParamRejection` —
  код (`Type`, `Range`, `Choice`, `Length`, `Invalid`, `Link`), сообщение, участок строкового ввода
  `[begin, end)` и ожидаемое на этом месте.
* Сеттер — метод `ParamResult (T::*)(const Field&)` или вызываемое `(T&, const Field&)`;
  `void` не принимается, чтобы отказ не был тихим. С `executeOn` он выполняется в потоке
  владельца, а отказ по правилам туда не заходит.
* `ExportsView::rules(id)` отдаёт правила инструментам (help, GUI): диапазон, выбор,
  длину, признак своего сеттера и мягкий замок `locked`.
* `.locked()` помечает экспорт (параметр или действие, например `set` таблицы) как не предназначенный для случайной правки, не блокируя `Exports::set`; переключение в runtime — `ExportsView::setLocked(id, bool)` с уведомлением `ParamChange::Lock`.
* `.unit(std::string_view)` / `.unit(uint16_t)` привязывает к экспорту компактный интернированный `uint16_t` идентификатор единицы измерения (`0` — безразмерный); `ExportsView::unitSymbol(...)` возвращает исходную метку, а семантика и переводы единиц живут у потребителя.
* Параметр без правил и потока остаётся указателем на поле: ни памяти, ни проверок сверх
  приведения типа. Цена записи — в бенче `Lattice.bench Exports`.

`root.exports()` и `root.tree()` передают runtime views инфраструктурным объектам
(маршрутизация ввода, терминалы) обычными аргументами конструктора.

## Переопределение диапазона

`.range(min, max)` задаёт исходные границы в композиции. Инструменты могут заменить обе границы
одной записью. Если текущее значение выходит за предлагаемый диапазон, передайте новое значение
в той же операции.

```cpp
exports.setRange(id, {Lattice::Value{0.01}, Lattice::Value{0.5}}, Lattice::Value{0.1});
auto active = exports.rules(id);
auto changed = exports.rangeOverride(id);
exports.resetRange(id);
```

Операции возвращают `ParamResult`. При отказе правила остаются прежними. Сеттер значения работает
в потоке владельца и может отклонить запись. После успеха приходит `ParamChange::Range`, а при
явном значении или ссылке также событие обычной записи или установки ссылки. Пакет конфигурации самостоятельно хранит
переопределения. Параметр с объявленным диапазоном сохраняет тот же экспорт при его изменении.

## Ссылки экспортов

Экспорт может указывать на другой экспорт того же вида: параметр берёт значение цели, действие переадресует вызов.
Связь хранит ядро, поле и метод объекта обычные.

```cpp
theme.param("scene", palette.scene).follows("bg");      // по умолчанию — значение bg своего узла
exports.set(scene, Lattice::Value{"#3b4252"});          // своё значение: ссылка снята
view.set(view.resolveExport(scene), Lattice::Value{"&bg"});            // снова ссылка, `\&` — буквальный `&`
view.link(reload, "/Graphics/main/rebuild");            // действие: вызов идёт цели
```

* Имя ищется по очереди: экспорт своего узла, путь от корня (`/a/b/name`), иначе Context от узла ссылки.
  Сегмент пути — имя узла или его запись в дереве: тип безымянного узла (корень пакета — `/Theme/palette/acc`),
  `Тип:имя`.
  Неоднозначное имя — отказ `ParamError::Link` со списком путей кандидатов в `expected`.
* Проверки: тот же вид, у параметра совпадает тип значения (или поддерживаемое числовое приведение:
  `int64_t ↔ double` с `std::llround` и проверкой границ, `bool → int64_t/double`, а также скаляр от
  компоненты вектора `vec2/3/4` по суффиксу `.x`/`.y`/`.z`/`.w`), у действия те же аргументы, цель
  существует, без круга. Значение цели проходит правила и сеттер ссылки; отказ — ссылка не ставится.
* Запись цели проталкивается в ссылки по цепочке через их правила и поток владельца. Для read-only
  счётчиков, обновляемых с фонового потока (например шаги симуляции), используют заголовочный
  счётчик `Lattice::Revision` и `ParamBuild::watch(revision)`: фоновый поток вызывает
  `revision.bump()`, а `NodeOps::maintain()` автоматически дренирует изменения и рассылает
  `ParamChange::Follow` наблюдателям и последователям. Для низкоуровневой метаинфраструктуры
  (сериализация, история, мосты) доступ к `NodeSystem` вынесен явно за границу `<Lattice/Composition.hpp>`
  через `<Lattice/kernel/MetaAccess.hpp>` (`Lattice::Meta::system(...)`). Наблюдатели получают
  `ParamChange::Link`, когда ссылка поставлена, и `ParamChange::Follow`, когда значение пришло по ней;
  `follows` из композиции — без события.
* Цель снята с веткой: ссылка остаётся оборванной (`ExportsView::link(id)` — имя без цели), значение — последним,
  действие снова вызывает своё. Своя запись или новый `&имя` снимают оборванную ссылку. Если оборвавшаяся
  ранее ссылка снова появляется после сборки узла по тому же пути, `NodeOps::reportBuilds()` автоматически
  переподключает её (`ParamChange::Follow`); создание новой ссылки на ещё не существующий путь по-прежнему
  сразу отклоняется.
* Цена: признак «есть ссылка или зависимые» — байт в `Export`, сами связи — только у таких экспортов. Запись и
  вызов без ссылок не медленнее (`Lattice.bench Exports`): действие-ссылка подменяет функцию своего слота, проверки
  на пути вызова нет.

### Динамические алиасы (прокси-экспорты)

Если узел явно разрешает динамические алиасы в композиции (`branch.allowAliases()`), на нём можно
создавать прокси-экспорты без собственного хранения через `ExportsView::addAlias(owner, name, targetPath, boundArgs)`
и снимать через `removeAlias(id)` (проверка: `allowsAliases(owner)`, `isAlias(id)`).

```cpp
auto menu = root.branch("menu");
menu.allowAliases();

ExportsView view = root.exports();
view.addAlias(menu.id(), "dt", "/Universe/settings/dt");
const Lattice::Value step{int64_t(5)};
view.addAlias(menu.id(), "step5", "/Universe/advance", std::span{&step, 1});
```

* Прокси-экспорт прозрачно форвардит `value`/`set`/`invoke`/`rules`/`unit`/`locked`/`rangeOverride` на цель:
  параметры, действия и выборы выглядят как обычные экспорты узла `menu`.
* `ExportLink::boundArgs` привязывает ведущие позиционные аргументы к действию (partial application:
  при вызове сначала передаются `boundArgs`, а любые явно переданные аргументы дописываются после них).
* Узел без `allowAliases()` отклоняет `addAlias` ошибкой `ParamError::Link` — опечатка в конфигурации
  обычного узла не создаёт случайных экспортов.

## Проверки

- `tests/SlotComposition_tests.cpp` — вывод API, снимки, retirement потребителей,
  ожидание readiness, откат сборки и проверка владельца/поколения.
- `tests/Focus_tests.cpp` — локальный выбор, наследование, reset, типы и валидность
  handles, неизменность внедрённых ссылок, ожидание lifecycle и ошибки пересборки.
- `tests/Composition_tests.cpp` — конструкторные связи, снимки коллекций, экспорты,
  внешний lifecycle и move-only capabilities.
- `tests/NodeContext_tests.cpp` — низкоуровневые роли и разрешение scopes.
- `tests/Service_tests.cpp` — сервис обычного объекта, idle/host, retirement и откат.
- `tests/Table_tests.cpp` — `Table` без экспортов, `exportTable` в композиции, ячейки как значения (`cell`/`set`, `columns`/`rows`/`set`).
- `tests/FileExports_tests.cpp` — самоэкспортируемые `exportFileVariants` и `exportFileSet` (динамические флажки, `path`/`paths`, уведомления `Follow`/`Remove`).
- `tests/ExportLinks_tests.cpp` — ссылки параметров и действий, цепочка, круг, отказы, неоднозначное имя,
  оборванная ссылка, `follows`.
- `tests/ParamRules_tests.cpp` — правила, отказы, свой сеттер, поток владельца, запись
  без ожидания и её доставка до уничтожения объекта.
- `tests/Collection_tests.cpp` — динамические коллекции `Collection<API>`, добавление/удаление в ветке, выбор реализации и связка с `candidates<API>()`/`configure`.
- `tests/KernelExtensions_tests.cpp` — вычисляемые `param`, `Revision::watch`, `candidatesFrom`, `NodeConfigure::candidates`/`name`/`path` и расширенные views.
- `tests/KernelFixes_tests.cpp` — инварианты реаллокации `Exports`/`Action`, порядок снятия экспортов при `destroyBranch`, замена слота с детьми, защита от дедлоков и списки кандидатов в ошибках неоднозначности.

В [примере](../../../examples/composition/README.md) `slow` наследует CPU, `fast`
выбирает GPU. Затем Focus ветки `fast` меняется на CPU, но уже созданный интегратор
продолжает работать с GPU. Это намеренное поведение до явной пересборки.

## Явные изменения параметров

`Exports::set(id, value)` и `ExportsView::set(resolved, value)` записывают параметр,
возвращают `ParamResult` и после принятой записи уведомляют `observeParameters(callback)`
событием `ParamChange::Set`.
`Exports::overrideValue(id, value)` применяет временное переопределение запуска (например `--set`),
разрывает исходящую ссылку, продвигает значение последователям (`Follow`) и уведомляет
наблюдателей событием `ParamChange::Override` без `Set` и `ParamMutation` (такие правки
не сохраняются в слой пользователя).
`Exports::reset(id)` / `ExportsView::reset(resolved)` уведомляют об удалении
переопределения (`Reset`), не меняя поле. При снятии параметра приходит `Remove`.
Подписка снимается через `unobserveParameters(token)` до уничтожения наблюдателя.
Ядро не хранит исходные значения и пользовательский слой; их политика принадлежит пакетам.

Слоям конфигурации нужно знать и о том, что собрано позже: `NodeOps::observeBuilds(callback)`
вызывается в конце сборки (`Builder::add`) и `maintain`, вне композиции, когда появились новые
узлы или экспорты (слот при замене реализации сохраняет узел, новая реализация приносит новые
экспорты). Сборка внутри callback сообщается после его возврата. `NodeRegistry::lastGeneration()`
и `Exports::size()` растут монотонно: по ним наблюдатель отличает новое от виденного.

Прямые записи в поля и raw-setter `ResolvedExport::set(object, value)` не уведомляют
наблюдателей (правила raw-setter проверяет так же): этот путь используется для временного ввода, например накопления
движения камеры. CLI и инспекторы используют явный `ExportsView::set`, чтобы
Serialization мог сохранить заданное пользователем значение независимо от дальнейшей
работы объекта. `reset` не восстанавливает исходное значение: оно появится при
новой композиции ветки без переопределения.

## Хук мутаций и границы транзакций

Ядро не хранит историю изменений (стек undo/redo и его политики — в пакетах потребителей),
но предоставляет `Mutations` (`NodeSystem::mutations`) и невладеющий handle `MutationsView` (`root.mutations()`):

* Пока подписчиков нет (`!mutations.recording()`), явные записи параметров не тратят время на чтение прежнего состояния.
* При наличии подписчика `Exports` (`set`, `link`, `unlink`, `changeRange`, а также переключения `Focus` и `Slot`)
  публикует `ParamMutation` со снимками `before`/`after`; отказы валидации и каскадные `ParamChange::Follow` не публикуются.
* `Builder::move` публикует `TreeMoveMutation` со старой и новой позициями (`oldParent`, `oldBefore`, `newParent`, `newBefore`).
* Действие `set` из `exportTable` публикует `TableCellMutation` (`node`, `generation`, `row`, `column`, `before`, `after`) после возврата из `executeOn`.
* Инфраструктурный код объединяет серию правок в транзакцию с категорией через `mutations.group(label, category)`
  (с `.commit()` / `.cancel()`), временно отключает запись при загрузке (`mutations.suppress()`) или добавляет
  собственный обратимый шаг (`mutations.record(CustomMutation{...})`).

```cpp
auto mutations = root.mutations();
{
    auto quiet = mutations.suppress(); // стартовая загрузка не попадает в историю
    loadInitialState();
}
{
    auto scope = mutations.group("layout", "layout");
    // несколько изменений параметров или перенос узлов в одной транзакции
}
```

Корневой объект композиции создаётся через `root.construct<T>(args...)`: он сохраняет идентичность пакета, владеет дочерними узлами и может объявляться сервисом. Объект уничтожается до принадлежащих ему детей, после остановки сервиса.

`construct` работает и на структурной ветке из `branch(name)`: узел ветки становится
узлом объекта, а дети, созданные до него, остаются его детьми. Так объект получает
зависимости от собственных детей (вьюпорт и его камера):

```cpp
auto viewport = root.branch("viewport");
auto camera = viewport.emplace<Camera>("camera");
viewport.construct<TestViewport, Viewport>(camera);
viewport.addSlot<Controller>("controller");         // единственная реализация — FreeCamera
```

Вложенная композиция находит объект, которому принадлежит, запросом
`owner<T>()`: снимок ближайшего предка, чей объект предоставляет `T`. Это не зависит
от имён, поэтому одинаковых веток может быть сколько угодно.

`obj.onMaintain(callback)` вызывает `callback(T&)` на host в каждом `maintain`, пока объект активен. Hook снимается вместе с lifecycle экземпляра; retiring-узлы не вызываются. Вложенный `maintain` не запускает hooks повторно. Используется CLI для исполнения принятых строк на host.

## Менеджер пакетов

Ядро мыслит **пакетами** (каталогами с `package.toml` и/или библиотекой с `lattice_package`), а не отдельными `.so`:

- **Обнаружение (`discover` / `rescan`)**: если в каталоге пакета есть `package.toml`, метаданные (`id`, `name`, `description`, `author`, `license`, `homepage`, `version`, `kernel_api`, `library`, `enabled`, `autoStart`, `[dependencies]`) читаются без `dlopen`; пакет без `library` работает как data-only. При отсутствии `package.toml` метаданные читаются из `lattice_package` временным открытием библиотеки — неактивные и заблокированные пакеты не держат `.so` открытыми. Те же поля `description`, `author`, `license`, `homepage`, а также `lifecycle` (`PackageLifecycle::Hot` / `PackageLifecycle::RestartRequired`) и `autoStart` (по умолчанию `true`) задаются в `constinit Lattice::Package`.
- **Горячая загрузка и выгрузка (`enable` / `unload`)**:
  - `enable(id, recursive)` проверяет граф зависимостей и при `recursive = true` включает выключенные зависимости в топологическом порядке;
  - `unload(id, cascade, protectedHost)` проверяет обратные зависимости (`dependents`) и защиту активного `host`-сервиса, отправляет живые ветки пакета в retire, очищает слоты с его реализациями, удаляет его `Blueprints`, сбрасывает указатели хранения осиротевших типов и закрывает динамическую библиотеку (`dlclose`/`FreeLibrary`). Если ветки ещё не готовы к уничтожению или вызов идёт из `onMaintain`, выгрузка безопасно завершается в `NodeOps::maintain()` через `finishUnloads()`.
- **Инспекция и системный узел `Packages`**:
  - `root.packages()` возвращает read-only `PackagesView` (`list()`, `info(id)`, `dependents(id)`).
  - `Runtime` публикует под `Root` узел `Packages` (`PackageHost`, `FileSet`) с действиями `list`, `info`, `rescan`, `enable`, `disable`, агрегированным статусом живости, параметром `paths` и плоскими `bool`-параметрами `<id>` прямо на `Packages` (участвуют в стандартных слоях `config/Startup.toml` → `user/runtime.yaml` → экспорт в TOML без отдельного механизма хранения). Переключение `<id>` вызывает `enable`/`unload` или отмечает необходимость перезапуска при `lifecycle == PackageLifecycle::RestartRequired`; пакеты с `autoStart = true` автоматически запускают безымянную ветку при загрузке, а пакеты с `autoStart = false` создают именованные ветки из явных секций конфигурации или глобальными `add` / `del` (`del` защищает активный `host`-сервис).

```cpp
auto view = root.packages();
for (const auto& pkg : view.list()) {
    // pkg.id, pkg.version, pkg.status, pkg.dependencies, pkg.requiredBy, pkg.implementations, pkg.instances
}
```
