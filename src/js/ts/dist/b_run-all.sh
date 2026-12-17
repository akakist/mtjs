#!/bin/bash
# b_run-all.sh — совместимость: полный набор теперь идёт через pipeline.sh.
# Пайплайн сам поднимает свежий кластер, готовит $HOME/mtjs-regress и
# останавливает всё по Ctrl-C.
exec "$(dirname "$0")/pipeline.sh" --suite full "$@"
