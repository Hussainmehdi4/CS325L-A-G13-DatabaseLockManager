#!/usr/bin/env python3
"""Draw the recovery means and sample standard deviations as a PNG."""
import argparse
import csv
from pathlib import Path
import struct
import zlib

# Five-column, seven-row glyphs for the chart labels.
FONT={
 "0":"0E11131519110E","1":"040C040404040E","2":"0E11010204081F",
 "3":"1E01010E01011E","4":"02060A121F0202","5":"1F10101E01011E",
 "6":"0E10101E11110E","7":"1F010204080808","8":"0E11110E11110E",
 "9":"0E11110F01010E","A":"0E11111F111111","B":"1E11111E11111E",
 "C":"0E11101010110E","D":"1E11111111111E","E":"1F10101E10101F",
 "F":"1F10101E101010","G":"0E11101711110F","H":"1111111F111111",
 "I":"0E04040404040E","J":"0702020212120C","K":"11121418141211",
 "L":"1010101010101F","M":"111B1515111111","N":"11191915131311",
 "O":"0E11111111110E","P":"1E11111E101010","Q":"0E11111115120D",
 "R":"1E11111E141211","S":"0F10100E01011E","T":"1F040404040404",
 "U":"1111111111110E","V":"11111111110A04","W":"11111115151B11",
 "X":"11110A040A1111","Y":"11110A04040404","Z":"1F01020408101F",
 "-":"0000001F000000",".":"00000000000C0C"," ":"00000000000000"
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

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--csv",type=Path,default=Path("graphs/extra_recovery.csv"))
    p.add_argument("--out",type=Path,default=Path("graphs/extra_recovery.png"))
    args=p.parse_args()
    with args.csv.open(newline="") as f: rows=list(csv.DictReader(f))
    maximum=max(float(r["mean_ms"])+float(r["stddev_ms"]) for r in rows)
    top=max(100,((int(maximum)//500)+1)*500)
    c=Canvas(900,520); ink=(35,48,62); grid=(220,226,232)
    left,right,upper,bottom=100,850,80,420
    def x(k): return left+(right-left)*k/10
    def y(ms): return bottom-(bottom-upper)*ms/top
    c.text(100,20,"RECOVERY TIME BY KILLED TRANSACTIONS",ink,2)
    c.text(10,52,"MS",ink,2)
    for i in range(6):
        v=top*i/5; yy=y(v)
        c.line(left,yy,right,yy,grid); c.text(12,yy-7,str(round(v)),ink,2)
    for k in (0,2,4,6,8,10):
        c.line(x(k),upper,x(k),bottom,grid)
        c.text(x(k)-5,bottom+12,str(k),ink,2)
    c.line(left,upper,left,bottom,ink,2); c.line(left,bottom,right,bottom,ink,2)
    for approach,color,legend in (("cleanup",(35,132,94),"CLEANUP"),
                                  ("timeout",(196,90,41),"TIMEOUT")):
        points=sorted((int(r["k"]),float(r["mean_ms"]),float(r["stddev_ms"]))
                      for r in rows if r["approach"]==approach)
        previous=None
        for k,mean,sd in points:
            xx,yy=x(k),y(mean)
            c.line(xx,y(max(0,mean-sd)),xx,y(mean+sd),color,2)
            for edge in (max(0,mean-sd),mean+sd): c.line(xx-5,y(edge),xx+5,y(edge),color,2)
            if previous: c.line(*previous,xx,yy,color,3)
            c.line(xx-3,yy,xx+3,yy,color,4); previous=(xx,yy)
        lx=110 if approach=="cleanup" else 340
        c.line(lx,490,lx+22,490,color,3); c.text(lx+30,483,legend,ink,2)
    c.text(380,453,"KILLED OF 30",ink,2)
    args.out.parent.mkdir(parents=True,exist_ok=True); c.save(args.out)
    print("Wrote",args.out)

if __name__=="__main__":
    main()
