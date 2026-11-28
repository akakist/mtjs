#!/bin/sh
# Обёртка для ranlib: гасим «has no symbols» от пустых TU (ошибки не прячем).
exec /usr/bin/ranlib "$@" 2>/dev/null
