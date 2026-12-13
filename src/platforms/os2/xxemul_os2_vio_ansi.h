/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_VIO_ANSI_H
#define XXEMUL_OS2_VIO_ANSI_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct xxemul_os2_vio_ansi {
    unsigned escape, index, params[8];
    uint8_t attr;
} xxemul_os2_vio_ansi;

static void os2_vio_ansi_clear(uint8_t *cells, unsigned first, unsigned end, uint8_t attr)
{
    while (first < end) { cells[first*2u]=' '; cells[first*2u+1u]=attr; ++first; }
}
static void os2_vio_ansi_row(uint8_t *cells, uint16_t *row)
{
    if (*row < 24u) ++*row;
    else { memmove(cells,cells+160u,24u*160u); os2_vio_ansi_clear(cells,24u*80u,25u*80u,7u); }
}
static void os2_vio_ansi_byte(xxemul_os2_vio_ansi *s, uint8_t *cells, uint16_t *row, uint16_t *col, uint8_t ch, int newline_cr)
{
    static const uint8_t vga[8]={0,4,2,6,1,5,3,7};
    if (s->escape==1u) {
        s->escape=0;
        if (ch=='[') { memset(s->params,0,sizeof(s->params)); s->index=0; s->escape=2; }
        return;
    }
    if (s->escape==2u) {
        if (ch>='0' && ch<='9') { unsigned *p=&s->params[s->index]; *p=*p<1000u?*p*10u+ch-'0':9999u; return; }
        if (ch==';') { if(s->index<7u)++s->index; return; }
        s->escape=0;
        { unsigned n=s->params[0]?s->params[0]:1u; unsigned p=(unsigned)*row*80u+*col;
          switch(ch) {
          case 'A': *row=(uint16_t)(n>*row?0:*row-n); break;
          case 'B': *row=(uint16_t)(n>24u-*row?24u:*row+n); break;
          case 'C': *col=(uint16_t)(n>79u-*col?79u:*col+n); break;
          case 'D': *col=(uint16_t)(n>*col?0:*col-n); break;
          case 'G': *col=(uint16_t)(n>80u?79u:n-1u); break;
          case 'H': case 'f': *row=(uint16_t)(n>25u?24u:n-1u); n=s->params[1]?s->params[1]:1u; *col=(uint16_t)(n>80u?79u:n-1u); break;
          case 'J': if(s->params[0]==2)os2_vio_ansi_clear(cells,0,2000,s->attr); else if(s->params[0]==1)os2_vio_ansi_clear(cells,0,p+1,s->attr);else os2_vio_ansi_clear(cells,p,2000,s->attr);break;
          case 'K': if(s->params[0]==2)os2_vio_ansi_clear(cells,*row*80u,*row*80u+80u,s->attr);else if(s->params[0]==1)os2_vio_ansi_clear(cells,*row*80u,p+1u,s->attr);else os2_vio_ansi_clear(cells,p,*row*80u+80u,s->attr);break;
          case 'm': for(unsigned i=0;i<=s->index;i++){n=s->params[i];if(n==0)s->attr=7;else if(n==1)s->attr|=8;else if(n==22)s->attr&=0xf7;else if(n>=30&&n<=37)s->attr=(uint8_t)((s->attr&0xf8)|vga[n-30]);else if(n>=40&&n<=47)s->attr=(uint8_t)((s->attr&0x8f)|(vga[n-40]<<4));}break;
          }
        }
        return;
    }
    if(ch==27u){s->escape=1;return;}
    if(ch=='\r'){*col=0;return;}
    if(ch=='\n'){if(newline_cr)*col=0;os2_vio_ansi_row(cells,row);return;}
    if(ch=='\b'){if(*col)--*col;return;}
    if(ch=='\a')return;
    { unsigned count=ch=='\t'?8u-(*col&7u):1u;
      for(unsigned j=0;j<count;j++){unsigned p=((unsigned)*row*80u+*col)*2u;cells[p]=ch=='\t'?' ':ch;cells[p+1u]=s->attr;if(++*col==80u){*col=0;os2_vio_ansi_row(cells,row);}}
    }
}
static void os2_vio_ansi_feed(xxemul_os2_vio_ansi *s, uint8_t *cells, uint16_t *row, uint16_t *col, const uint8_t *data, size_t size, int newline_cr)
{ for(size_t i=0;i<size;i++)os2_vio_ansi_byte(s,cells,row,col,data[i],newline_cr); }
#endif
