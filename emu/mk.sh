U=$(python3 -c "import unicorn,os;print(os.path.dirname(unicorn.__file__))")
gcc -O2 -I$U/include emu.c -o emu $U/lib/libunicorn.so.2 -Wl,-rpath,$U/lib -lm 2>&1 | grep -E 'error|undefined'
