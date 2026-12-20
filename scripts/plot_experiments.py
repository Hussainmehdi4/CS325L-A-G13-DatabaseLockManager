#!/usr/bin/env python3
"""Plot G13 experiment CSVs (uses matplotlib when installed, stdlib PNG fallback otherwise)."""
import argparse
import csv
from pathlib import Path
import struct
import sys
import zlib

# Pure-Python PNG fallback (same clean style as extra-feature/plot.py).
FONT={
 "0":"0E11131519110E","1":"040C040404040E","2":"0E11010204081F","3":"1E01010E01011E",
 "4":"02060A121F0202","5":"1F10101E01011E","6":"0E10101E11110E","7":"1F010204080808",
 "8":"0E11110E11110E","9":"0E11110F01010E","A":"0E11111F111111","B":"1E11111E11111E",
 "C":"0E11101010110E","D":"1E11111111111E","E":"1F10101E10101F","F":"1F10101E101010",
 "G":"0E11101711110F","H":"1111111F111111","I":"0E04040404040E","J":"0702020212120C",
 "K":"11121418141211","L":"1010101010101F","M":"111B1515111111","N":"11191915131311",
 "O":"0E11111111110E","P":"1E11111E101010","Q":"0E11111115120D","R":"1E11111E141211",
 "S":"0F10100E01011E","T":"1F040404040404","U":"1111111111110E","V":"11111111110A04",
 "W":"11111115151B11","X":"11110A040A1111","Y":"11110A04040404","Z":"1F01020408101F",
 "-":"0000001F000000",".":"00000000000C0C"," ":"00000000000000","%":"18190204081303",
 "(":"02040808080402",")":"08040202020408",":":"000C0C000C0C00","/":"01010204081010",
}

class Canvas:
    def __init__(self,w,h):
        self.w,self.h=w,h
        self.data=bytearray([255])*(w*h*3)
    def dot(self,x,y,c):
        x,y=int(x),int(y)
        if 0<=x<self.w and 0<=y<self.h:
            n=(y*self.w+x)*3; self.data[n:n+3]=bytes(c)
    def line(self,x,y,X,Y,c,width=1):
        x,y,X,Y=map(round,(x,y,X,Y))
        dx,dy=abs(X-x),-abs(Y-y); sx=1 if x<X else -1; sy=1 if y<Y else -1
        err=dx+dy
        while True:
            for a in range(width):
                for b in range(width): self.dot(x+a,y+b,c)
            if x==X and y==Y: break
            e=2*err
            if e>=dy: err+=dy; x+=sx
            if e<=dx: err+=dx; y+=sy
    def text(self,x,y,s,c,scale=2):
        for ch in s.upper():
            glyph=FONT.get(ch,FONT[" "])
            for row in range(7):
                bits=int(glyph[row*2:row*2+2],16)
                for col in range(5):
                    if bits & (1<<(4-col)):
                        for a in range(scale):
                            for b in range(scale): self.dot(x+col*scale+a,y+row*scale+b,c)
            x+=6*scale
    def save(self,path):
        def chunk(kind,data):
            return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
        rows=b"".join(b"\0"+self.data[y*self.w*3:(y+1)*self.w*3] for y in range(self.h))
        path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",self.w,self.h,8,2,0,0,0))+
                         chunk(b"IDAT",zlib.compress(rows))+chunk(b"IEND",b""))

def plot_fallback(out_path, title, xlabel, ylabel, series, xticks=None):
    all_x=[pt[0] for _,_,pts in series for pt in pts]
    all_y=[pt[1]+pt[2] for _,_,pts in series for pt in pts]
    xmin,xmax=min(all_x),max(all_x)
    if xmin==xmax: xmax=xmin+1
    ymax=max(all_y) if all_y else 1.0
    if ymax<=0: ymax=1.0
    top=ymax*1.12
    c=Canvas(940,540); ink=(35,48,62); grid=(220,226,232)
    left,right,upper,bottom=105,890,78,430
    def sx(v): return left+(right-left)*(v-xmin)/(xmax-xmin)
    def sy(v): return bottom-(bottom-upper)*v/top
    c.text(105,22,title,ink,2)
    c.text(12,50,ylabel,ink,2)
    for i in range(6):
        v=top*i/5; yy=sy(v)
        c.line(left,yy,right,yy,grid)
        label=f"{v:.0f}" if top>=20 else f"{v:.1f}"
        c.text(12,yy-7,label,ink,2)
    ticks=xticks if xticks is not None else sorted(set(all_x))
    for xv in ticks:
        xx=sx(xv)
        c.line(xx,upper,xx,bottom,grid)
        c.text(xx-8,bottom+12,str(int(xv) if xv==int(xv) else xv),ink,2)
    c.line(left,upper,left,bottom,ink,2); c.line(left,bottom,right,bottom,ink,2)
    colors=[(35,132,94),(196,90,41),(57,121,173)]
    for idx,(label,_,pts) in enumerate(series):
        col=colors[idx%len(colors)]
        prev=None
        for xv,yv,sd in pts:
            xx,yy=sx(xv),sy(yv)
            lo,hi=sy(max(0.0,yv-sd)),sy(yv+sd)
            c.line(xx,lo,xx,hi,col,2)
            c.line(xx-5,lo,xx+5,lo,col,2); c.line(xx-5,hi,xx+5,hi,col,2)
            if prev: c.line(prev[0],prev[1],xx,yy,col,3)
            c.line(xx-3,yy,xx+3,yy,col,4)
            prev=(xx,yy)
        lx=110+idx*280
        c.line(lx,502,lx+24,502,col,3); c.text(lx+32,495,label,ink,2)
    c.text(360,462,xlabel,ink,2)
    out_path.parent.mkdir(parents=True,exist_ok=True)
    c.save(out_path)

def draw(out_path, title, xlabel, ylabel, series, xticks=None):
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        fig, ax = plt.subplots(figsize=(8.2, 4.8), dpi=140)
        for label, color, pts in series:
            xs=[p[0] for p in pts]; ys=[p[1] for p in pts]; es=[p[2] for p in pts]
            ax.errorbar(xs, ys, yerr=es, marker="o", capsize=4, linewidth=2, color=color, label=label)
        ax.set_title(title)
        ax.set_xlabel(xlabel)
        ax.set_ylabel(ylabel)
        if xticks is not None:
            ax.set_xticks(xticks)
        ax.grid(True, linestyle="--", alpha=0.45)
        ax.legend()
        fig.tight_layout()
        fig.savefig(out_path)
        plt.close(fig)
        print(f"Wrote {out_path} (matplotlib)")
    except ImportError:
        plot_fallback(out_path, title, xlabel, ylabel, series, xticks)
        print(f"Wrote {out_path} (stdlib PNG fallback; install python3-matplotlib for matplotlib plots)")

def load_series(csv_path, key_col, key_val, x_col, y_col, sd_col):
    pts=[]
    with csv_path.open(newline="") as f:
        for r in csv.DictReader(f):
            if r[key_col]==key_val:
                pts.append((float(r[x_col]), float(r[y_col]), float(r[sd_col])))
    return sorted(pts)

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--graphs", type=Path, default=Path("graphs"))
    args=p.parse_args()
    g=args.graphs

    if (g/"m1_aborts.csv").exists():
        draw(g/"m1_aborts.png",
             "M1: Aborted Transactions vs Concurrency",
             "Concurrent transactions", "Aborted transactions (count)",
             [("Deadlock Detection", "#23845e", load_series(g/"m1_aborts.csv","policy","detect","txns","mean_aborts","stddev_aborts")),
              ("Wait-Die", "#c45a29", load_series(g/"m1_aborts.csv","policy","waitdie","txns","mean_aborts","stddev_aborts"))],
             xticks=list(range(5,55,5)))

    if (g/"m2_waiting.csv").exists():
        draw(g/"m2_waiting.png",
             "M2: Average Waiting Time (SJF vs RR, q=3, tick=10 ms)",
             "Number of transactions", "Average waiting time (ms)",
             [("SJF", "#23845e", load_series(g/"m2_waiting.csv","policy","sjf","txns","mean_wait_ms","stddev_wait_ms")),
              ("RR", "#c45a29", load_series(g/"m2_waiting.csv","policy","rr","txns","mean_wait_ms","stddev_wait_ms"))],
             xticks=list(range(10,110,10)))

    if (g/"m3_hitratio.csv").exists():
        draw(g/"m3_hitratio.png",
             "M3: Buffer Pool Hit Ratio (FIFO vs LRU)",
             "Buffer pool size (frames)", "Page hit ratio (%)",
             [("FIFO", "#c45a29", load_series(g/"m3_hitratio.csv","policy","fifo","frames","mean_hit_ratio_pct","stddev_hit_ratio_pct")),
              ("LRU", "#23845e", load_series(g/"m3_hitratio.csv","policy","lru","frames","mean_hit_ratio_pct","stddev_hit_ratio_pct"))],
             xticks=[2,4,8,16,32])

    if (g/"extra_recovery.csv").exists():
        draw(g/"extra_recovery.png",
             "Extra: Lock Recovery Time (Cleanup vs Timeout=2000 ms)",
             "Killed lock-holding transactions (of 30)", "Recovery time to first waiter grant (ms)",
             [("Cleanup", "#23845e", load_series(g/"extra_recovery.csv","approach","cleanup","k","mean_ms","stddev_ms")),
              ("Timeout", "#c45a29", load_series(g/"extra_recovery.csv","approach","timeout","k","mean_ms","stddev_ms"))],
             xticks=[0,2,4,6,8,10])

if __name__=="__main__":
    main()
