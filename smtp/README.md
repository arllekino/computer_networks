# Лабораторная работа 7. SMTP-клиент

SMTP-клиент на C++ с поддержкой STARTTLS/SSL, авторизации и вложений. Для TLS нужен OpenSSL.

## Сборка

```bash
cmake -S . -B build
cmake --build build
```

На macOS OpenSSL ставится через `brew install openssl@3`, на Linux через `apt install libssl-dev`.

## Запуск

```bash
./build/smtp_client --server HOST --port PORT --from ADDR --to ADDR [--subject TEXT] [--body TEXT] [--attach FILE]
```

Остальные параметры: `--starttls`, `--ssl`, `--user LOGIN` (пароль из `$SMTP_PASSWORD` или с клавиатуры),
`--quiet`. Полный список выводит `--help`.

## SMTP-сервер

Для проверки использовался локальный сервер `aiosmtpd`, он печатает полученные письма в консоль:

```bash
pip install aiosmtpd
python3 -m aiosmtpd -n -l 127.0.0.1:2525 -c aiosmtpd.handlers.Debugging
```

```bash
./build/smtp_client --server 127.0.0.1 --port 2525 --from sender@example.com --to recipient@example.com
```

Для отправки на настоящий ящик подходит `smtp.yandex.ru`, порт 587 со STARTTLS. Нужен пароль
приложения, адрес в `--from` должен совпадать с логином:

```bash
./build/smtp_client --server smtp.yandex.ru --port 587 --starttls --user you@yandex.ru --from you@yandex.ru --to you@yandex.ru --subject "Тест" --body "Привет" --attach photo.jpg
```
