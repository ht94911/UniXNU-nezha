// SPDX-License-Identifier: BSD-2-Clause-Patent
// Actual array-backed seed identity, for an existing packed APFS seed.
#include "../VolatileBacking.h"
#include <CommonCrypto/CommonDigest.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
struct Ops {uint8_t *allocate(){return (uint8_t *)calloc(1,4096);}};
int main(int argc,char **argv) {
 assert(argc==2);FILE *f=fopen(argv[1],"rb");assert(f);fseek(f,0,SEEK_END);long bytes=ftell(f);assert(bytes>=32&&bytes<=0x10000000);rewind(f);std::vector<uint8_t> data(bytes);assert(fread(data.data(),1,bytes,f)==(size_t)bytes);fclose(f);
 uint64_t logical=0;assert(ramPackedLayout(data.data(),data.size(),&logical)&&ramUseArrayBacking(logical,1,0));
 std::vector<uint8_t *> pages(logical/4096);RamSparseDisk d={pages.data(),logical,0};Ops ops;assert(ramSparseImport(d,data.data(),data.size(),ops));
 CC_SHA256_CTX c;uint8_t out[32];ramArraySeedIdentity(d,c,[](CC_SHA256_CTX &c){CC_SHA256_Init(&c);},[](CC_SHA256_CTX &c,const void *p,size_t n){CC_SHA256_Update(&c,p,(CC_LONG)n);},[](CC_SHA256_CTX &c,uint8_t *p){CC_SHA256_Final(p,&c);},out);
 for(auto b:out)printf("%02x",b);printf(" %llu %llu\n",(unsigned long long)logical,(unsigned long long)d.resident);for(auto p:pages)free(p);
}
