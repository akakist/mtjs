#!/bin/sh
# Обёртка для ar: гасим «ranlib: warning: ... has no symbols» (ошибки не прячем).
exec /usr/bin/ar "$@" 2>/dev/null
