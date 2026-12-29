# Read by every test. The simulated speaker runs one of Sharp's scripts, which can't be published:
# set STOCK to init.d/S10factorymode, taken out of the etc.tar of your own backup.
STOCK=${STOCK:-/tmp/stock/S10factorymode}
[ -s "$STOCK" ] || { echo "SKIPPED: the tests need STOCK=path/to/S10factorymode from the etc.tar of your own speaker's backup"; exit 0; }
STOCK=$(realpath "$STOCK"); export STOCK
export LICENSES=/dev/null # only the real packages need the notices
