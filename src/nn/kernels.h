// SPDX-License-Identifier: Apache-2.0
#include <immintrin.h>
#include <math.h>
#include <string.h>
static const float zero[1024] __attribute__((aligned(64)));
enum { SCRATCH=1<<18, SCRATCH2=1<<17 };
static float *scratch, *scratch2;
// y[rows][out] = x[rows][in] * m + b ; m in panels of 16 outputs
static void gemm_n(float*y,int ys,const float*x,const float*m,const float*b,int rows,int in,int out){
  for(int j=0;j<out;j+=16,m+=16*in){
    int left=out-j<16?out-j:16;
    for(int r=0;r<rows;){
      int k=rows-r>=6?6:rows-r; __m256 a[6][2];
      const __m256 b0=_mm256_loadu_ps(b+j),b1=_mm256_loadu_ps(b+j+8);
#define K(n) { for(int q=0;q<n;q++)a[q][0]=b0,a[q][1]=b1; const float*x0=x+r*in; \
        for(int i=0;i<in;i++){const __m256 u=_mm256_load_ps(m+16*i),v=_mm256_load_ps(m+16*i+8); \
          for(int q=0;q<n;q++){const __m256 c=_mm256_broadcast_ss(x0+q*in+i);a[q][0]=_mm256_fmadd_ps(c,u,a[q][0]);a[q][1]=_mm256_fmadd_ps(c,v,a[q][1]);}}}
      if(k==6)K(6) else if(k>=4){k=4;K(4)} else if(k>=2){k=2;K(2)} else K(1)
#undef K
      for(int q=0;q<k;q++){float*d=y+(r+q)*ys+j;
        if(left==16){_mm256_storeu_ps(d,a[q][0]);_mm256_storeu_ps(d+8,a[q][1]);}
        else{float t[16];_mm256_storeu_ps(t,a[q][0]);_mm256_storeu_ps(t+8,a[q][1]);memcpy(d,t,left*4u);}}
      r+=k;}}
}
// one row: six panels at a time, so the additions of one step do not wait for each other
static void gemm_1(float*y,const float*x,const float*m,const float*b,int in,int out){
  int j=0;const int P=16*in;
  for(;j+96<=out;j+=96,m+=6*P){__m256 a[12];for(int q=0;q<12;q++)a[q]=_mm256_loadu_ps(b+j+8*q);
    for(int i=0;i<in;i++){const __m256 c=_mm256_broadcast_ss(x+i);
      for(int q=0;q<6;q++){const float*p=m+q*P+16*i;a[2*q]=_mm256_fmadd_ps(c,_mm256_load_ps(p),a[2*q]);a[2*q+1]=_mm256_fmadd_ps(c,_mm256_load_ps(p+8),a[2*q+1]);}}
    for(int q=0;q<12;q++)_mm256_storeu_ps(y+j+8*q,a[q]);}
  if(j<out)gemm_n(y+j,out,x,m,b+j,1,in,out-j);
}
static void gemm(float*y,const float*x,const float*m,const float*b,int rows,int in,int out){if(rows==1)gemm_1(y,x,m,b,in,out);else gemm_n(y,out,x,m,b,rows,in,out);}
static inline __m256 vexp(__m256 x){
  x=_mm256_max_ps(_mm256_min_ps(x,_mm256_set1_ps(88)),_mm256_set1_ps(-87));
  const __m256 n=_mm256_round_ps(_mm256_mul_ps(x,_mm256_set1_ps(1.44269504f)),_MM_FROUND_TO_NEAREST_INT|_MM_FROUND_NO_EXC);
  __m256 r=_mm256_fnmadd_ps(n,_mm256_set1_ps(0.693359375f),x);r=_mm256_fnmadd_ps(n,_mm256_set1_ps(-2.12194440e-4f),r);
  __m256 p=_mm256_set1_ps(1.9875691500e-4f);
#define S(c) p=_mm256_fmadd_ps(p,r,_mm256_set1_ps(c));
  S(1.3981999507e-3f)S(8.3334519073e-3f)S(4.1665795894e-2f)S(1.6666665459e-1f)S(5.0000001201e-1f)S(1)S(1)
#undef S
  return _mm256_mul_ps(p,_mm256_castsi256_ps(_mm256_slli_epi32(_mm256_add_epi32(_mm256_cvtps_epi32(n),_mm256_set1_epi32(127)),23)));
}
static void vsigmoid(float*y,const float*x,int n){for(int i=0;i<n;i+=8){float t[8]={0};int k=n-i<8?n-i:8;__m256 v;if(k==8)v=_mm256_loadu_ps(x+i);else{memcpy(t,x+i,k*4u);v=_mm256_loadu_ps(t);}
  const __m256 o=_mm256_set1_ps(1);v=_mm256_div_ps(o,_mm256_add_ps(o,vexp(_mm256_sub_ps(_mm256_setzero_ps(),v))));if(k==8)_mm256_storeu_ps(y+i,v);else{_mm256_storeu_ps(t,v);memcpy(y+i,t,k*4u);}}}
static void vtanh(float*y,const float*x,int n){for(int i=0;i<n;i+=8){float t[8]={0};int k=n-i<8?n-i:8;__m256 v;if(k==8)v=_mm256_loadu_ps(x+i);else{memcpy(t,x+i,k*4u);v=_mm256_loadu_ps(t);}
  const __m256 o=_mm256_set1_ps(1),e=vexp(_mm256_mul_ps(v,_mm256_set1_ps(-2)));v=_mm256_div_ps(_mm256_sub_ps(o,e),_mm256_add_ps(o,e));if(k==8)_mm256_storeu_ps(y+i,v);else{_mm256_storeu_ps(t,v);memcpy(y+i,t,k*4u);}}}
static void lnorm(float*y,const float*x,const float*g,const float*b,int rows,int n,float eps){for(int r=0;r<rows;r++,x+=n,y+=n){float m=0,v=0;for(int i=0;i<n;i++)m+=x[i];m/=n;for(int i=0;i<n;i++)v+=(x[i]-m)*(x[i]-m);v=1/sqrtf(v/n+eps);for(int i=0;i<n;i++)y[i]=(x[i]-m)*v*g[i]+b[i];}}
// ONNX gate order: update z, reset r, new h; reset applied after the matrix. y[seq][dirs][h]
static void gru(float*y,const float*x,const float*W,const float*R,const float*b,const float*rb,int S,int X,int H,int D,int back){
  float h[512] __attribute__((aligned(32)))={0},u[1536] __attribute__((aligned(32))),z[1024] __attribute__((aligned(32))),n[512] __attribute__((aligned(32)));
  gemm(scratch,x,W,b,S,X,3*H);
  for(int k=0;k<S;k++){const int t=back?S-1-k:k;const float*a=scratch+t*3*H;gemm(u,h,R,rb,1,H,3*H);
    for(int i=0;i<2*H;i++)z[i]=a[i]+u[i];vsigmoid(z,z,2*H);
    for(int i=0;i<H;i++)n[i]=a[2*H+i]+z[H+i]*u[2*H+i];vtanh(n,n,H);
    float*o=y+(t*D+back)*H;for(int i=0;i<H;i++)o[i]=h[i]=z[i]*h[i]+(1-z[i])*n[i];}
}
static void conv(float*y,const float*x,const float*m,const float*b,int ic,int ih,int iw,int oc,int ow,int kw,int sw,int p){
  const int n=ic*ih*kw;float*c=scratch;
  if(kw==1&&sw==1)for(int r=0;r<n;r+=8)for(int o=0;o<ow;o++)for(int q=r;q<r+8&&q<n;q++)c[o*n+q]=x[q*iw+o];
  else for(int o=0;o<ow;o++){float*d=c+o*n;for(int r=0;r<ic*ih;r++)for(int k=0;k<kw;k++){const int q=o*sw+k-p;*d++=q<0||q>=iw?0:x[r*iw+q];}}
  gemm(scratch2,c,m,b,ow,n,oc);
  for(int i=0;i<oc;i+=8)for(int o=0;o<ow;o++)for(int q=i;q<i+8&&q<oc;q++)y[q*ow+o]=scratch2[o*oc+q];
}
static void dconv(float*y,const float*x,const float*w,const float*b,int c,int iw,int ow,int kw,int sw,int p){
  float t[2048];memset(t,0,sizeof t);
  for(int i=0;i<c;i++,x+=iw,y+=ow,w+=kw){memcpy(t+p,x,iw*4u);const float a=b?b[i]:0;
    if(kw==3&&sw==1)for(int o=0;o<ow;o++)y[o]=a+w[0]*t[o]+w[1]*t[o+1]+w[2]*t[o+2];
    else for(int o=0;o<ow;o++){float s=a;for(int k=0;k<kw;k++)s+=w[k]*t[o*sw+k];y[o]=s;}}
}
