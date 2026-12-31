# For make.sh and apple.sh: what the engine is made of. Has P from them.
ours() { ls *.c "$P"/base/*.c "$P"/base/*.m "$P"/keep/*.c "$P"/press/*.c "$P"/film/flow.c "$P"/crypto/sha2.c "$P"/crypto/aes.c "$P"/crypto/aes_gcm.c "$P"/crypto/curve25519.c; }
