# Проверка того, чего нет в заводской: частота, полоса, автосет
import subprocess,os,sys,re
from cmp import *
import cmp as c
c.OURS=True
def go(name,sig,ev,wait,env={}):
    return run('../fw/dso138.bin','x_'+name,(sig,ev,wait,()),3000,'N',env)
def sheet(out,names):
    ims=[rgb(load(f'../out/N_x_{n}.raw')) for n in names]
    while len(ims)%3: ims.append(ims[0]*0)
    Image.fromarray(np.vstack([np.hstack(ims[i:i+3]) for i in range(0,len(ims),3)])).save(out)
M=press('OK',1100)+press('OK')          # измерения и снова Running
A=rep('SEL',2)+press('SEL')+press('INC')
if __name__=='__main__':
    sq='square 1000 420 432'
    T1=[('f_01ms',sq,M+tb(21),900),('f_50us',sq,M+tb(22),900),('f_05ms',sq,M+tb(19),900),
        ('p_2ms',sq,M+tb(17),900),('p_20ms',sq,M+tb(14),3500),('p_01s',sq,M+tb(12),5500),
        ('p_sine','sine 7 300 0',M+tb(13),4000),('p_sl20','sine 11 300 0',M+tb(14),3500),('p_dc','dc 0 0 200',M+tb(15),2500)]
    T2=[(n,g,M+tb(b)+A,w) for n,g,b,w in (('a_1k',sq,12,9000),('a_30k','sine 30000 400 0',14,5000),('a_90k','sine 90000 400 0',18,3500),
        ('a_alias','sine 25300 400 0',18,3500),('a_50','sine 50 400 100',22,4000),('a_5','square 5 400 0',22,8000),
        ('a_20','square 20 400 432',18,4000),('a_none','dc 0 0 100',18,7000),('a_4','sine 4 300 300',19,8000))]
    T3=[('b_off','sine 50 400 0',M+tb(18)+A+[(2500,'')]+press('DEC'),1500),('b_chg','sine 5000 400 0',M+A+[(2500,'sig sine 200 400 0')],3500),
        ('b_hold','sine 5000 400 0',M+A+[(2500,'')]+press('OK'),500),
        ('b_norm','square 1000 400 0',M+tb(14)+rep('SEL',1)+press('INC')+rep('SEL',2)+press('INC'),4000),
        ('b_save',sq,M+tb(14)+[(1500,'')]+press('SAVE')+[(1500,'')]+tb(16)+[(1500,'')]+press('LOAD'),1500),
        ('b_roll','sine 3 400 0',M+tb(12),6000)]
    L=T1+T2+T3
    with ThreadPoolExecutor(2) as ex: o=list(ex.map(lambda x:go(*x),L))
    print([l for l in ''.join(o).split('\n') if 'ERR' in l or 'BAD' in l])
    for i,t in enumerate((T1,T2,T3)): sheet(f'../out/new{i+1}.png',[l[0] for l in t])
