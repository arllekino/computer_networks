# Лабораторная работа. Веб-сервер

HTTP-сервер на C++, отдает файлы из каталога `www`. Если файла нет, возвращает 404.

## Архитектура

Есть два режима:

- `async` (по умолчанию): один поток, неблокирующие сокеты и kqueue на macOS или epoll на Linux.
  Каждое соединение либо читает запрос, либо отправляет ответ. Если сокет не готов к записи,
  сервер переходит к другим соединениям.
- `thread`: основной поток принимает подключения, каждое обслуживается в отдельном `std::thread`.

```mermaid
stateDiagram-v2
    state "Чтение запроса" as Reading
    state "Отправка ответа" as Writing
    [*] --> Reading: accept
    Reading --> Writing: заголовки получены
    Writing --> Writing: сокет занят, ждем готовности к записи
    Writing --> Reading: keep-alive
    Writing --> [*]: Connection close
    Reading --> [*]: таймаут или разрыв
```

Так обрабатывается каждое соединение в режиме `async`.

Разбор запроса (`HttpRequest.h`) и выбор ответа (`RequestHandler.h`) общие для обоих режимов.
Content-Type определяется по расширению файла, файлы отправляются частями по 64 КБ.
Путь проверяется через `realpath()`, запросы вида `/../` за пределы `www` получают 404.
Поддерживаются GET и HEAD, на остальные методы сервер отвечает 405.

По Ctrl+C сервер перестает принимать новые подключения и дожидается отправки начатых ответов.

## Сборка

```bash
cmake -S . -B build
cmake --build build
```

## Запуск

```bash
./build/webserver
```

Дальше открыть http://localhost:8080/. Параметры: `--port`, `--root` (каталог сайта),
`--mode async|thread`, `--quiet`.

## Проверка

```bash
curl -i http://localhost:8080/
curl -i http://localhost:8080/style.css
curl -i http://localhost:8080/missing.html
curl -i -X POST http://localhost:8080/
```
