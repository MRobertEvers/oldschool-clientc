# formcensus: links the rscache objects `make -C 3rd/rscache/tools cachepack`
# built for a tree (its tools/build/), so the same source builds against two
# trees. RSCACHE names the tree's 3rd/rscache; OUT where the binary goes.
#
#   make -C 3rd/rscache/tools cachepack
#   make -C 3rd/rscache/tools/formcensus OUT=/tmp/x/formcensus_new
#   make -C 3rd/rscache/tools/formcensus RSCACHE=/tmp/wt_old/3rd/rscache OUT=/tmp/x/formcensus_old

RSCACHE ?= $(abspath ..)/..
THIRD   := $(RSCACHE)/..
OUT     ?= formcensus
CC      ?= cc
CFLAGS  ?= -std=c11 -g -O2 -Wall -Wextra -Wno-unused-parameter -Wno-pointer-sign -Wno-clobbered
CFLAGS  += -D_GNU_SOURCE -I$(RSCACHE)/include -I$(RSCACHE)/src -I$(RSCACHE) \
	-I$(THIRD)/bzip -I$(THIRD)/miniz -I$(THIRD)/xteas -I$(THIRD)/ini
OBJS    := $(addprefix $(RSCACHE)/tools/build/,rscache_unity.o bzip.o bzip_encode.o miniz.o xteas.o ini.o bmp.o)

.PHONY: all
all: $(OUT)

$(OUT): formcensus.c $(OBJS)
	$(CC) $(CFLAGS) -o $@ formcensus.c $(OBJS) -lm -lpthread
