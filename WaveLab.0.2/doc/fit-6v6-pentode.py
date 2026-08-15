import numpy as np, os, json
from scipy.optimize import least_squares
S=os.environ['S']
# GE 6V6-GT / 5V6-GT sheet ET-T914, CLASS A1 AMPLIFIER, all three columns
DATA=[ # vp    vg2   vg1    ip     ig2    gm      rp
      (180.0,180.0,-8.5, 29e-3,3.0e-3,3700e-6,50e3),
      (250.0,250.0,-12.5,45e-3,4.5e-3,4100e-6,50e3),
      (315.0,225.0,-13.0,34e-3,2.2e-3,3750e-6,80e3)]
def sp(z,c): return np.where(z>30,z/c,np.log1p(np.exp(np.clip(z,-60,30)))/c)
def model(vg1,vg2,vp,P):
    G,C,mu_s,mu_p,a,kr,gam=P
    ik=G*np.power(np.maximum(sp(C*(vg1+vg2/mu_s+vp/mu_p),C),1e-30),gam)
    p=(2/np.pi)*np.arctan(np.maximum(vp,0.0)/(kr*np.maximum(vg2,1.0)))   # knee scales with Vg2
    s=a+(1-a)*(1-p)
    return ik*(1-s), ik*s
def resid(lp):
    P=np.exp(lp); out=[]
    for vp,vg2,vg1,ipt,igt,gmt,rpt in DATA:
        ip,ig=model(vg1,vg2,vp,P); h=1e-4
        gm=(model(vg1+h,vg2,vp,P)[0]-model(vg1-h,vg2,vp,P)[0])/(2*h)
        dp=(model(vg1,vg2,vp+1,P)[0]-model(vg1,vg2,vp-1,P)[0])/2
        out += [np.log(ip/ipt), np.log(ig/igt), np.log(gm/gmt), np.log((1/dp)/rpt)]
    return out
P0=np.log([7.4e-4,1.0,8.86,331.0,0.052,0.064,1.5])
r=least_squares(resid,P0,xtol=1e-15,ftol=1e-15,gtol=1e-15,max_nfev=20000)
P=np.exp(r.x); G,C,mu_s,mu_p,a,kr,gam=P
print('6V6-GT PENTODE fitted to ALL THREE datasheet columns (12 residuals, 7 params)')
print('  G=%.6g  C=%.4g  mu_screen=%.4g  mu_plate=%.5g'%(G,C,mu_s,mu_p))
print('  screen-share a=%.5g  knee-ratio kr=%.5g  gamma=%.4g'%(a,kr,gam))
print('  rms |log residual| %.4f   worst %.4f\n'%(np.sqrt(np.mean(np.array(resid(r.x))**2)),np.max(np.abs(resid(r.x)))))
print('  Vp/Vg2/Vg1        Ip mA          Ig2 mA         gm uS          rp k')
for vp,vg2,vg1,ipt,igt,gmt,rpt in DATA:
    ip,ig=model(vg1,vg2,vp,P); h=1e-4
    gm=(model(vg1+h,vg2,vp,P)[0]-model(vg1-h,vg2,vp,P)[0])/(2*h)
    dp=(model(vg1,vg2,vp+1,P)[0]-model(vg1,vg2,vp-1,P)[0])/2
    print('  %3d/%3d/%5.1f   %5.2f (%4.1f) %+5.1f%%  %5.2f (%4.1f) %+6.1f%%  %4.0f (%4.0f) %+5.1f%%  %5.1f (%4.1f) %+6.1f%%'%(
        vp,vg2,vg1, ip*1e3,ipt*1e3,100*(ip/ipt-1), ig*1e3,igt*1e3,100*(ig/igt-1),
        gm*1e6,gmt*1e6,100*(gm/gmt-1), (1/dp)/1e3,rpt/1e3,100*((1/dp)/rpt-1)))
json.dump(dict(G=G,C=C,mu_s=mu_s,mu_p=mu_p,a=a,kr=kr,gamma=gam),open(S+'/pent_final.json','w'),indent=1)
print('\nTARGET PLATE CURVES  Ip (mA), Vg2=250 V')
print('  Vg1     Vp=50   100     150     200     250     300     350     400')
for vg1 in [0,-5,-10,-12.5,-15,-20,-25,-30]:
    print('  %5.1f %s'%(vg1,'  '.join('%6.2f'%(model(vg1,250.0,vp,P)[0]*1e3) for vp in [50,100,150,200,250,300,350,400])))
