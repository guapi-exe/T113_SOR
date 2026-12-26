#!/bin/sh
# Preserve the existing receiver CLI while its verified executable lives in RAM.
exec /bin/sh /etc/dsc-storage/start.sh native "$@"
