cd /tmp/s2; python3 - <<'P'
import re,os
E='/home/claude/dso138/esp/'
s=open(E+'esp.ino').read()
s=s[s.index('#define FW_VER'):].replace('extern "C" bool verifyRollbackLater','static bool verifyRollbackLater')
def inc(m):
    t=open(E+m.group(1)).read(); return re.sub(r'#include "(\w+\.h)"',lambda k:inc(k) if os.path.exists(E+k.group(1)) else '',t).replace('#pragma once','').replace('#include <stdint.h>','')
s=re.sub(r'#include "(\w+\.h)"',inc,s)
open('body.inc','w').write(s)
P
U=$(python3 -c "import unicorn,os;print(os.path.dirname(unicorn.__file__))")
[ -f ff.o ] || gcc -O1 -c ff.c ffsystem.c
g++ -g -O2 -w -fpermissive -std=gnu++20 -I$U/include sim.cpp ff.o ffsystem.o $U/lib/libunicorn.so.2 -Wl,-rpath,$U/lib -lpthread -lcrypto -o esim 2>&1 | grep -E "error" | head -30
