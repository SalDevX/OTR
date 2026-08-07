/* Analytic s-domain transfer function of the Wave Lab tone stack + volume pot.
 *
 * Vout(s)/Vin(s) = (b0 + b1 s + ... + b4 s^4) / (a0 + a1 s + ... + a4 s^4)
 *
 * DERIVED, not transcribed: generated with sympy directly from the same
 * netlist rebuild() stamps in wavelab.c, so it matches THIS circuit including
 * the blackface fixed-mid leg and the bright cap. Verified against the
 * plugin's own MNA to 5.4e-12 dB over 20 Hz..20 kHz across all four topology
 * variants and the pot clamp edges.
 *
 * No CAPS/GPL code was used. The method is David Yeh's published analysis;
 * the algebra here is our own circuit's.
 *
 * b[0] is identically zero -- c1 and c2/c3 block every DC path from in to the
 * wiper -- so the numerator is really 4 terms, not 5.
 *
 * Conductances, matching rebuild():
 *   gs  = 1/rs                 gt1 = 1/(rt*(1-t))     gt2 = 1/(rt*t)
 *   gb  = 1/(rb*b)             gm  = 1/rmfix  (deluxe) or 1/(rm_val*m)
 *   gv1 = 1/(rv*(1-vol))       gv2 = 1/(rv*vol)       gl  = 1/rleak
 *   cbr = 0 when the bright cap is not fitted
 */
#ifndef OTR_STACK_TF_H
#define OTR_STACK_TF_H

static void stack_tf(double gs, double gt1, double gt2, double gb, double gm,
                     double gv1, double gv2, double gl,
                     double c1, double c2, double c3, double cbr,
                     double b[5], double a[5])
{
    const double x0 = c1*gb;
    const double x1 = gm*x0;
    const double x2 = gt2*x0;
    const double x3 = gm*gt2;
    const double x4 = c1*x3;
    const double x5 = gb*gt2;
    const double x6 = c2*x5;
    const double x7 = c2*x3;
    const double x8 = c3*x5;
    const double x9 = gs*gt1;
    const double x10 = gv1*x9;
    const double x11 = c2*x0;
    const double x12 = gm*gt1;
    const double x13 = gv1*x12;
    const double x14 = gs*gt2;
    const double x15 = gv1*x11;
    const double x16 = gt1*gt2;
    const double x17 = c1*c2;
    const double x18 = x13*x17;
    const double x19 = gv1*x14;
    const double x20 = x17*x19;
    const double x21 = gt2*gv1;
    const double x22 = x12*x21;
    const double x23 = c3*x0;
    const double x24 = gv1*x16;
    const double x25 = c1*c3;
    const double x26 = gt2*x10;
    const double x27 = cbr*x12;
    const double x28 = gs*x0;
    const double x29 = cbr*x9;
    const double x30 = x14*x27;
    const double x31 = c2*c3;
    const double x32 = c1*x30 + c2*x30 + gm*x20 + gs*x18 + x10*x11 + x10*x23 + x11*x13 + x13*x23 + x14*x15 + x15*x16 + x17*x22 + x19*x23 + x2*x29 + x22*x25 + x23*x24 + x25*x26 + x26*x31 + x27*x28 + x29*x6 + x29*x8;
    const double x33 = c3*x17;
    const double x34 = cbr*x11;
    const double x35 = x17*x27;
    const double x36 = x14*x17;
    const double x37 = c3*cbr;
    const double x38 = x0*x37;
    const double x39 = gt2*x37;
    const double x40 = c1*x12;
    const double x41 = x39*x9;
    const double x42 = c1*x41 + c2*x41 + c3*x18 + c3*x20 + cbr*gm*x36 + gs*x35 + gt2*x35 + x10*x33 + x11*x27 + x11*x29 + x12*x38 + x14*x34 + x14*x38 + x16*x34 + x16*x38 + x24*x33 + x38*x9 + x39*x40;
    const double x43 = x12 + x14 + x16 + x9;
    const double x44 = x17*x37;
    const double x45 = gl*gm;
    const double x46 = gb*gv1;
    const double x47 = gl*gt2;
    const double x48 = gv2*x3;
    const double x49 = gm*gv2;
    const double x50 = gt2*gv2;
    const double x51 = x21*x45;
    const double x52 = gl*gs;
    const double x53 = x0*x12;
    const double x54 = x0*x14;
    const double x55 = gv1*x28;
    const double x56 = x0*x9;
    const double x57 = x0*x19;
    const double x58 = gs*gv2;
    const double x59 = x14*x40;
    const double x60 = c1*x19;
    const double x61 = x13*x14;
    const double x62 = c2*x12;
    const double x63 = gb*x47;
    const double x64 = gl*x46;
    const double x65 = c2*x9;
    const double x66 = gb*x10;
    const double x67 = c2*gl;
    const double x68 = c2*x16;
    const double x69 = gb*x50;
    const double x70 = gv2*x46;
    const double x71 = gv2*x66;
    const double x72 = x14*x62;
    const double x73 = c2*x13;
    const double x74 = c3*x12;
    const double x75 = c3*x9;
    const double x76 = c3*x16;
    const double x77 = c3*x47;
    const double x78 = c3*x50;
    const double x79 = gb*x27;
    const double x80 = gl*x11;
    const double x81 = x2*x45;
    const double x82 = gv2*x11;
    const double x83 = x0*x7;
    const double x84 = x12*x17;
    const double x85 = gv1*x45;
    const double x86 = gs*x17;
    const double x87 = gv1*x49;
    const double x88 = c2*gv2;
    const double x89 = gv1*x4;
    const double x90 = gl*x23;
    const double x91 = gv1*x23;
    const double x92 = gv2*x23;
    const double x93 = x25*x47;
    const double x94 = x19*x25;
    const double x95 = x25*x50;
    const double x96 = cbr*x28;
    const double x97 = cbr*x54;
    const double x98 = cbr*x14;
    const double x99 = c1*x98;
    const double x100 = x31*x47;
    const double x101 = gl*x31;
    const double x102 = x31*x50;
    const double x103 = gv2*x31;
    const double x104 = gb*x67;
    const double x105 = gb*gv2;
    const double x106 = c2*x27;
    const double x107 = x12*x37;
    const double x108 = gb*gl;
    const double x109 = x108*x37;
    const double x110 = x105*x37;
    const double x111 = x37*x9;
    const double x112 = gl*x33;
    const double x113 = gt2*x45;
    const double x114 = gv1*x33;
    const double x115 = gv2*x33;
    const double x116 = cbr*x86;
    const double x117 = gl*x37;
    const double x118 = c1*x14;
    const double x119 = gv2*x37;
    b[0] = 0;
    b[1] = x10*(x1 + x2 + x4 + x6 + x7 + x8);
    b[2] = x32;
    b[3] = x42;
    b[4] = x43*x44;
    a[0] = x9*(gb*x48 + gv1*x48 + x3*x46 + x45*x46 + x45*x5 + x46*x47 + x46*x49 + x46*x50 + x51);
    a[1] = c1*x61 + c2*x61 + c2*x71 + c3*gl*x66 + c3*x71 + gb*x30 + gl*x30 + gl*x57 + gl*x59 + gl*x72 + gv2*x30 + gv2*x57 + gv2*x59 + gv2*x72 + x1*x19 + x10*x2 + x10*x6 + x10*x77 + x10*x78 + x10*x8 + x13*x28 + x13*x6 + x13*x77 + x13*x78 + x13*x8 + x29*x63 + x29*x69 + x45*x54 + x45*x55 + x45*x60 + x47*x56 + x47*x73 + x49*x54 + x49*x55 + x49*x60 + x50*x56 + x50*x73 + x52*x53 + x52*x73 + x52*x79 + x53*x58 + x58*x73 + x58*x79 + x62*x63 + x62*x64 + x62*x69 + x62*x70 + x63*x65 + x63*x74 + x63*x75 + x64*x68 + x64*x74 + x64*x76 + x65*x69 + x66*x67 + x68*x70 + x69*x74 + x69*x75 + x70*x74 + x70*x76;
    a[2] = c2*x81 + c3*gv2*x89 + c3*x81 + cbr*x104*x16 + cbr*x105*x68 + gb*x29*x88 + gl*x94 + gl*x97 + gv1*x83 + gv2*x83 + gv2*x94 + gv2*x97 + x1*x98 + x10*x101 + x10*x103 + x100*x12 + x100*x9 + x101*x13 + x101*x24 + x102*x12 + x102*x9 + x103*x13 + x103*x24 + x104*x29 + x105*x107 + x106*x47 + x106*x50 + x106*x52 + x106*x58 + x107*x108 + x107*x47 + x107*x50 + x109*x16 + x109*x9 + x110*x16 + x110*x9 + x111*x47 + x111*x50 + x12*x80 + x12*x82 + x12*x90 + x12*x92 + x12*x93 + x12*x95 + x14*x80 + x14*x82 + x14*x90 + x14*x92 + x15*x45 + x15*x47 + x15*x49 + x15*x50 + x15*x52 + x15*x58 + x16*x80 + x16*x82 + x16*x90 + x16*x92 + x17*x51 + x22*x31 + x23*x48 + x23*x85 + x23*x87 + x25*x51 + x27*x6 + x27*x8 + x3*x91 + x32 + x36*x45 + x36*x49 + x45*x96 + x45*x99 + x47*x84 + x47*x91 + x49*x96 + x49*x99 + x50*x84 + x50*x91 + x52*x84 + x52*x91 + x58*x84 + x58*x91 + x67*x79 + x79*x88 + x80*x9 + x82*x9 + x85*x86 + x86*x87 + x88*x89 + x9*x90 + x9*x92 + x9*x93 + x9*x95;
    a[3] = c1*x39*x45 + cbr*x113*x17 + cbr*x4*x88 + cbr*x83 + x103*x4 + x112*x12 + x112*x14 + x112*x16 + x112*x9 + x113*x33 + x114*x47 + x114*x50 + x114*x52 + x114*x58 + x115*x12 + x115*x14 + x115*x16 + x115*x9 + x116*x45 + x116*x49 + x117*x118 + x117*x62 + x117*x65 + x118*x119 + x119*x4 + x119*x62 + x119*x65 + x119*x68 + x16*x37*x67 + x3*x38 + x31*x89 + x33*x85 + x33*x87 + x34*x45 + x34*x47 + x34*x49 + x34*x50 + x34*x52 + x34*x58 + x38*x45 + x38*x47 + x38*x49 + x38*x50 + x38*x52 + x38*x58 + x39*x62 + x42;
    a[4] = x44*(x3 + x43 + x45 + x47 + x49 + x50 + x52 + x58);
}

#endif
