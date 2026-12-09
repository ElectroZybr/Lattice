# lattice-messages

Примитив структурных сообщений и вложенных операций без зависимости от runtime **Lattice**,
форматирования терминала и файлового вывода.

## Граница

- Зависит только от `lattice-tools` (ради `Lattice::ExceptionBase`). Не зависит от `Lattice`
  runtime и `lattice-logger`.
- Подключение: `#include <lattice-messages/Messages.hpp>`, цель/пакет `lattice-messages`.
- Чего не делает: не форматирует текст под консоль/UI, не пишет в stdout/файлы и не хранит историю
  сообщений — этим занимаются подписчики (`lattice-logger`, пакеты интерфейса и журнала).

```cpp
Lattice::Message::info("PackageManager", "Loaded package '{}'", id);
Lattice::Message::exception(error);                   // тег, what() и std::source_location
Lattice::Message::exception("App", stdError);         // с fallback-источником для std::exception

Lattice::MessageScope scope("PackageManager", "Loading '{}'", id);
scope.finish("Done");                                  // ScopeBegin / ScopeEnd с elapsedUs

Lattice::MessageSubscription all([](const Lattice::Message& msg) { /* ... */ });
Lattice::MessageSubscription problems(
    [](const Lattice::Message& msg) { /* ... */ },
    Lattice::MessageFilter::events(Lattice::MessageLevelMask::Problems));
```

```sh
xmake build -y lattice-messages lattice-messages.tests && xmake run -y lattice-messages.tests
```
