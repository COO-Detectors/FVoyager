#include <fitsio.h>
#include <stdio.h>
#include <string.h>
static int go(int swap){ fitsfile*f; int s=0,n=0; long nx[2]={64,8}; short d[512]; char*h=0; char v[32];
 for(int i=0;i<512;i++)d[i]=i; remove("h.fits"); fits_create_file(&f,"h.fits",&s);
 fits_set_compression_type(f,RICE_1,&s); fits_create_img(f,USHORT_IMG,2,nx,&s); unsigned short u[512]; for(int i=0;i<512;i++)u[i]=i; fits_write_img(f,TUSHORT,1,512,u,&s); fits_close_file(f,&s);
 if(s){fits_report_error(stdout,s);return 1;}
 /* rewrite the header with BSCALE/BZERO before ZIMAGE, as LSST test-stand files have them */
 if(swap){ FILE*p=fopen("h.fits","r+b"); static char b[2880*40]; size_t len=fread(b,1,sizeof b,p); char*x=b+2880; int z=-1,q=-1,e=-1,o=-1;
  for(size_t i=0;x+i*80<b+len;i++){char*c=x+i*80; if(!strncmp(c,"ZIMAGE  ",8))z=i; if(!strncmp(c,"BSCALE  ",8))q=i; if(!strncmp(c,"BZERO   ",8))o=i; if(!strncmp(c,"END     ",8)){e=i;break;}}
  printf("cards: ZIMAGE %d BSCALE %d BZERO %d END %d\n",z,q,o,e); if(q>z){ char a[160]; memcpy(a,x+o*80,80); memcpy(a+80,x+q*80,80); int lo=o<q?o:q; memmove(x+(z+2)*80,x+z*80,(lo-z)*80); memcpy(x+z*80,a,160);} fseek(p,0,0); fwrite(b,1,len,p); fclose(p);}
 fits_open_file(&f,"h.fits",READONLY,&s); fits_movabs_hdu(f,2,0,&s); fits_convert_hdr2str(f,0,0,0,&h,&n,&s); printf("%s: status %d, %d keywords\n",swap?"BSCALE/BZERO first":"as written",s,n); if(s)fits_report_error(stdout,s); s=0; fits_close_file(f,&s); return 0;}
int main(){float v; fits_get_version(&v); printf("CFITSIO %.4f\n",v); go(0); go(1); return 0;}
