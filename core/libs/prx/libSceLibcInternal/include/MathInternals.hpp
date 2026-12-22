#pragma once

#include <cstdint>

#include "SceTypes.hpp"
#include <cstdint>
#include "prx/libc/include/X87Math.hpp"

extern "C" {

double APS5_VABI _Atan_nid_postfix(double x, int flags);
double APS5_VABI _Dtento_nid_postfix(double* value, std::int64_t power, int* error);
double APS5_VABI _Erfc_nid_postfix(double x);
float APS5_VABI _FAtan_nid_postfix(float x, int flags);
float APS5_VABI _FDtento_nid_postfix(float* value, std::int64_t power, int* error);
float APS5_VABI _FErfc_nid_postfix(float x);
float APS5_VABI _FHypot_nid_postfix(float x, float y, int* exponent);
float APS5_VABI _FLogpoly_nid_postfix(float w);
float APS5_VABI _FPow_nid_postfix(float x, float y, short* exponent);
unsigned int APS5_VABI _FQuad_nid_postfix(float* px, int retcode);
unsigned int APS5_VABI _FQuadph_nid_postfix(float* px, float phase);
float APS5_VABI _FRint_nid_postfix(float x);
float APS5_VABI _FSincos_nid_postfix(float x, float* cosine);
float APS5_VABI _FTan_nid_postfix(float x, int quadrants);
float APS5_VABI _FTgamma_nid_postfix(float x);
float* APS5_VABI _FXp_addh_nid_postfix(float* p, int n, float x);
float* APS5_VABI _FXp_addx_nid_postfix(float* p, int n, const float* q, int m);
float APS5_VABI _FXp_getw_nid_postfix(const float* parts, int count);
float* APS5_VABI _FXp_invx_nid_postfix(float* p, int n, float* scratch);
float* APS5_VABI _FXp_ldexpx_nid_postfix(float* p, int n, int scale);
float* APS5_VABI _FXp_movx_nid_postfix(float* p, int n, const float* q);
float* APS5_VABI _FXp_mulh_nid_postfix(float* p, int n, float x);
float* APS5_VABI _FXp_mulx_nid_postfix(float* p, int n, const float* q, int m, float* scratch);
float* APS5_VABI _FXp_setn_nid_postfix(float* p, int n, std::int64_t x);
float* APS5_VABI _FXp_setw_nid_postfix(float* p, int n, float x);
float* APS5_VABI _FXp_sqrtx_nid_postfix(float* p, int n, float* scratch);
float* APS5_VABI _FXp_subx_nid_postfix(float* p, int n, const float* q, int m);
double APS5_VABI _Hypot_nid_postfix(double x, double y, int* exponent);
X87LongDouble APS5_VABI _LAtan_nid_postfix(X87LongDouble x, int flags);
X87LongDouble APS5_VABI _LDtento_nid_postfix(X87LongDouble* value, std::int64_t power, int* error);
X87LongDouble APS5_VABI _LErfc_nid_postfix(X87LongDouble x);
X87LongDouble APS5_VABI _LHypot_nid_postfix(X87LongDouble x, X87LongDouble y, int* exponent);
X87LongDouble APS5_VABI _LLogpoly_nid_postfix(X87LongDouble w);
X87LongDouble APS5_VABI _LPow_nid_postfix(X87LongDouble x, X87LongDouble y, short* exponent);
unsigned int APS5_VABI _LQuad_nid_postfix(X87LongDouble* px, int retcode);
unsigned int APS5_VABI _LQuadph_nid_postfix(X87LongDouble* px, X87LongDouble phase);
X87LongDouble APS5_VABI _LRint_nid_postfix(X87LongDouble x);
X87LongDouble APS5_VABI _LSincos_nid_postfix(X87LongDouble x, X87LongDouble* cosine);
X87LongDouble APS5_VABI _LTan_nid_postfix(X87LongDouble x, int quadrants);
X87LongDouble APS5_VABI _LTgamma_nid_postfix(X87LongDouble x);
X87LongDouble* APS5_VABI _LXp_addh_nid_postfix(X87LongDouble* p, int n, X87LongDouble x);
X87LongDouble* APS5_VABI _LXp_addx_nid_postfix(X87LongDouble* p, int n, const X87LongDouble* q, int m);
X87LongDouble APS5_VABI _LXp_getw_nid_postfix(const X87LongDouble* p, int n);
X87LongDouble* APS5_VABI _LXp_invx_nid_postfix(X87LongDouble* p, int n, X87LongDouble* scratch);
X87LongDouble* APS5_VABI _LXp_ldexpx_nid_postfix(X87LongDouble* p, int n, int scale);
X87LongDouble* APS5_VABI _LXp_movx_nid_postfix(X87LongDouble* p, int n, const X87LongDouble* q);
X87LongDouble* APS5_VABI _LXp_mulh_nid_postfix(X87LongDouble* p, int n, X87LongDouble x);
X87LongDouble* APS5_VABI _LXp_mulx_nid_postfix(X87LongDouble* p, int n, const X87LongDouble* q, int m, X87LongDouble* scratch);
X87LongDouble* APS5_VABI _LXp_setn_nid_postfix(X87LongDouble* p, int n, std::int64_t x);
X87LongDouble* APS5_VABI _LXp_setw_nid_postfix(X87LongDouble* p, int n, X87LongDouble x);
X87LongDouble* APS5_VABI _LXp_sqrtx_nid_postfix(X87LongDouble* p, int n, X87LongDouble* scratch);
X87LongDouble* APS5_VABI _LXp_subx_nid_postfix(X87LongDouble* p, int n, const X87LongDouble* q, int m);
double APS5_VABI _Logpoly_nid_postfix(double w);
int APS5_VABI _Nnl_nid_postfix();
double APS5_VABI _Pow_nid_postfix(double x, double y, short* exponent);
unsigned int APS5_VABI _Quad_nid_postfix(double* px, int retcode);
unsigned int APS5_VABI _Quadph_nid_postfix(double* px, double phase);
double APS5_VABI _Rint_nid_postfix(double x);
double APS5_VABI sceLibcInternalSignificand_nid_no_patch(double x);
float APS5_VABI sceLibcInternalSignificandF_nid_no_patch(float x);
double APS5_VABI _Tgamma_nid_postfix(double x);
double APS5_VABI _Xp_getw_nid_postfix(const double* p, int n);
double* APS5_VABI _Xp_setn_nid_postfix(double* p, int n, std::int64_t x);
double* APS5_VABI _Xp_setw_nid_postfix(double* p, int n, double x);
double* APS5_VABI _Xp_addh_nid_postfix(double* p, int n, double x0);
double* APS5_VABI _Xp_mulh_nid_postfix(double* p, int n, double x0);
double* APS5_VABI _Xp_movx_nid_postfix(double* p, int n, const double* q);
double* APS5_VABI _Xp_addx_nid_postfix(double* p, int n, const double* q, int m);
double* APS5_VABI _Xp_subx_nid_postfix(double* p, int n, const double* q, int m);
double* APS5_VABI _Xp_ldexpx_nid_postfix(double* p, int n, int m);
double* APS5_VABI _Xp_mulx_nid_postfix(double* p, int n, const double* q, int m, double* ptemp2);
double* APS5_VABI _Xp_invx_nid_postfix(double* p, int n, double* ptemp4);
double* APS5_VABI _Xp_sqrtx_nid_postfix(double* p, int n, double* ptemp4);
float APS5_VABI _ZSt8_XLgammaf_nid_postfix(float x);
double APS5_VABI _ZSt8_XLgammad_nid_postfix(double x);
X87LongDouble APS5_VABI _ZSt8_XLgammae_nid_postfix(X87LongDouble x);

}
