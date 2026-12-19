# Quickstart: локальная разработка

Это быстрый путь для разработчика репозитория. Для реальных нод и faucet см.
[testnet.md](testnet.md) и [faucet.md](faucet.md).

## 1. Сборка

```bash
cd ~/mtjs/src/build
TMPDIR=~/tmp-build make -j8

cd ~/mtjs/src/js/tsi
./r.sh

cd ~/mtjs/src/js/ts
./r.sh
```

Бинарь: `~/mtjs/src/build/bin/mtjs`.

## 2. Ключи и genesis

`keys_test.json` и `genesis.json` не лежат в git. Если их нет:

```bash
cd ~/mtjs/src/js/ts/dist
~/mtjs/src/build/bin/keygen_genesis --users 5 --nodes 10 \
  --out-genesis genesis.json --out-keys keys_test.json
cp genesis.json storage/ && cp keys_test.json storage/
cp keys_test.json gym/
```

## 3. Тесты

Канонический запуск — из `src/js/ts/dist`:

```bash
~/mtjs/src/js/ts/dist/pipeline.sh
```

Пайплайн создаёт `$HOME/mtjs-regress`, синхронизирует туда `dist`, поднимает
свежий 10-нодовый кластер, прогоняет тесты и останавливает кластер.

```bash
./pipeline.sh --suite full
./pipeline.sh --suite storage
./pipeline.sh --suite byz
./pipeline.sh --suite recovery
./pipeline.sh --suite all
```

`Ctrl-C` или `kill` пайплайна убивает текущий тест и кластер. Для остаточной
очистки:

```bash
./pipeline.sh stop
./pipeline.sh status
```

`b_run-all.sh` — синоним `pipeline.sh --suite full`. Списки тестов:
`./pipeline.sh --list`.

## 4. Тестирование контракта

Текущий контрактный API и примеры — в
[contracts-dev.md](contracts-dev.md). Контракты пишутся на JS/TS (`src/js/tsi/src/contracts`)
и тестируются через нодовые сценарии (`chk-*`) или старый оффчейн
`test_runner` (архив — [legacy](../legacy/grain-contracts-jsi-runner.md)).

## 5. Что дальше

- Реальные ноды и SSH-туннели: [testnet.md](testnet.md).
- Faucet: [faucet.md](faucet.md).
- Восстановление раунда после падения нод: [recovery.md](recovery.md).
