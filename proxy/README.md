# Лабораторная работа 14. HTTP Web Proxy

## Сборка и запуск

Из корня репозитория:

```bash
cmake -S proxy -B proxy/build
cmake --build proxy/build -j
./proxy/build/proxy_server 8888 --cache proxy/cache --workers 8 --ttl 60
```

При общей сборке бинарник находится в `build/proxy/`.
Прокси слушает `127.0.0.1`, по Ctrl+C завершает потоки и выводит статистику.

| Параметр | По умолчанию |
| --- | --- |
| первый аргумент — порт | 8888 |
| `--cache path` | `cache` |
| `--workers N` | 8 |
| `--ttl N` | 60 с |
| `--timeout-ms N` | 5000 мс |

## Проверка

```bash
python3 -m http.server 8080 --bind 127.0.0.1 --directory webserver/www
```

Два одинаковых запроса дают MISS, затем HIT в логе прокси:

```bash
curl --noproxy '' -x http://127.0.0.1:8888 http://127.0.0.1:8080/index.html
curl --noproxy '' -x http://127.0.0.1:8888 http://127.0.0.1:8080/index.html
curl --noproxy '' -x http://127.0.0.1:8888 http://127.0.0.1:8080/gradient.png -o /tmp/proxied.png
cmp webserver/www/gradient.png /tmp/proxied.png
```
