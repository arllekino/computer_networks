# Лабораторная работа 13. UDP Pinger

## Сборка и запуск

Из корня репозитория:

```bash
cmake -S udp_pinger -B udp_pinger/build
cmake --build udp_pinger/build -j
./udp_pinger/build/udp_pinger_server 12000
```

```bash
./udp_pinger/build/udp_pinger_server 12000 --loss 30 --seed 42 --delay-ms 20
```

В разных терминалах:

```bash
./udp_pinger/build/udp_pinger_server 12000 --heartbeat --dead-ms 3000
./udp_pinger/build/udp_pinger_client localhost 12000 --heartbeat --count 10 --interval-ms 1000
```

Сервер различает клиентов по IP и порту, выводит ALIVE при первом пульсе,
DEAD после отсутствия пакетов и ALIVE при восстановлении. Старые sequence не обновляют
таймер. Потери сети могут вызвать ложный DEAD; порог должен превышать несколько интервалов пульса.

| Параметр | Где | По умолчанию |
| --- | --- | --- |
| `--count N` | клиент | 10 |
| `--timeout-ms N` | клиент | 1000 мс |
| `--interval-ms N` | клиент | 1000 мс |
| `--loss N` | сервер | 0% |
| `--delay-ms N` | echo-сервер | 0 мс |
| `--seed N` | сервер | 1 |
| `--heartbeat` | обе стороны | выключен |
| `--dead-ms N` | heartbeat-сервер | 3000 мс |

```bash
./build/tests/network_tests '[ping]'
```
