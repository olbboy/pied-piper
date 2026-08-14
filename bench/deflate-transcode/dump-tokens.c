#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "deflate_tokens.h"
static uint32_t rd32(const uint8_t*p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static uint16_t rd16(const uint8_t*p){return (uint16_t)(p[0]|(p[1]<<8));}
int main(int argc,char**argv){
    FILE*f=fopen(argv[1],"rb"); fseek(f,0,SEEK_END); long fsz=ftell(f); fseek(f,0,SEEK_SET);
    uint8_t*buf=malloc((size_t)fsz); if(fread(buf,1,(size_t)fsz,f)!=(size_t)fsz)return 1; fclose(f);
    long eo=-1; for(long i=fsz-22;i>=0&&i>fsz-70000;i--) if(!memcmp(buf+i,"PK\x05\x06",4)){eo=i;break;}
    uint32_t cdoff=rd32(buf+eo+16); uint16_t nent=rd16(buf+eo+10);
    FILE*o=fopen(argv[2],"wb"); size_t p=cdoff; uint64_t defl=0, hdrbits=0;
    for(uint16_t i=0;i<nent&&p+46<=(size_t)fsz;i++){
        if(memcmp(buf+p,"PK\x01\x02",4))break;
        uint16_t method=rd16(buf+p+10); uint32_t csize=rd32(buf+p+20);
        uint16_t nlen=rd16(buf+p+28),elen=rd16(buf+p+30),clen=rd16(buf+p+32);
        uint32_t lho=rd32(buf+p+42); p+=46+nlen+elen+clen;
        if(method!=8||csize==0||lho+30>(size_t)fsz)continue;
        uint16_t ln=rd16(buf+lho+26),le=rd16(buf+lho+28);
        size_t data=(size_t)lho+30+ln+le; if(data+csize>(size_t)fsz)continue;
        dfl_parse_t dp; if(dfl_parse(buf+data,csize,&dp)!=0){dfl_parse_free(&dp);continue;}
        defl+=csize;
        for(size_t b=0;b<dp.nblocks;b++) hdrbits+=dp.blocks[b].hdr_bits;
        for(size_t t=0;t<dp.ntoks;t++){
            dfl_tok_t*tk=&dp.toks[t];
            /* record: u8 kind, u8 a, u8 b, u16 x, u16 y */
            uint8_t rec[8];
            if(tk->lit<256){rec[0]=0;rec[1]=(uint8_t)tk->lit;rec[2]=0;rec[3]=rec[4]=rec[5]=rec[6]=0;}
            else{rec[0]=1;rec[1]=tk->lsym;rec[2]=tk->dsym;
                 rec[3]=(uint8_t)tk->lextra;rec[4]=(uint8_t)(tk->lextra>>8);
                 rec[5]=(uint8_t)tk->dextra;rec[6]=(uint8_t)(tk->dextra>>8);}
            rec[7]=0; fwrite(rec,1,8,o);
        }
        dfl_parse_free(&dp);
    }
    fclose(o);
    printf("deflate=%llu B  header=%llu bit\n",(unsigned long long)defl,(unsigned long long)hdrbits);
    return 0;
}
