1 rem c64 hi-res spirograph gallery
2 rem each design: curves, color, then per curve: type (1 hypo, -1 epi), ring, wheel, pen, angle
10 t=0:u=0:v=0:x=0:y=0:by=0:rm=0:e=0:d=0:k=0:p1=0:p2=0:p3=0:p4=0:te=0:dt=0
20 dim b(7),q(3),r(3),s(3),w(3),h(3),tm(20)
30 for i=0 to 7:b(i)=2^(7-i):next
40 poke 53280,0:poke 53265,peek(53265) or 32:poke 53272,peek(53272) or 8
50 n=0:ts=ti:sd=0
60 read nc:if nc=0 then 500
70 n=n+1:read c:cc=c*16
80 for i=8192 to 16191:poke i,0:next
90 for i=1024 to 2023:poke i,cc:next
100 m=0:for j=0 to nc-1:read q(j),r(j),s(j),w(j),h(j)
110 e=abs(r(j)-q(j)*s(j))+w(j):if e>m then m=e
120 next j
130 sc=115/m:t0=ti
140 for j=0 to nc-1:gosub 200:next j
150 tm(n)=ti-t0:sd=sd+tm(n)
160 wt=ti+180
170 get a$:if a$="" and ti<wt then 170
180 goto 60
200 rem draw curve j, scaled by sc
210 rm=r(j)-q(j)*s(j):d=w(j):e=q(j)*d:k=rm/s(j)
220 g=r(j):f=s(j)
230 if f then i=g-int(g/f)*f:g=f:f=i:goto 230
240 te=6.2831853*s(j)/g
250 dt=1.4/(sc*(abs(rm)+d*abs(k)))
260 a=h(j)*3.14159265/180:p1=sc*cos(a):p2=sc*sin(a):p3=.85*p2:p4=.85*p1
270 for t=0 to te step dt
280 u=rm*cos(t)+e*cos(k*t):v=rm*sin(t)-d*sin(k*t)
290 x=160+u*p1-v*p2:y=100+u*p3+v*p4
300 by=8192+(y and 248)*40+(x and 504)+(y and 7):poke by,peek(by) or b(x and 7)
310 next t:return
500 poke 53265,27:poke 53272,21:poke 53280,14
510 print chr$(147);"design   jiffies"
520 for i=1 to n:print i,tm(i):next
530 print "drawing";sd;"jiffies"
540 print "total";ti-ts;"jiffies"
1000 data 1,1, 1,55,33,45,0
1010 data 1,7, 1,96,36,30,0
1020 data 1,3, -1,60,20,30,0
1030 data 1,2, 1,84,60,72,0
1040 data 2,5, 1,75,30,62,0, 1,75,30,62,36
1050 data 1,10, -1,48,18,40,0
1060 data 1,12, -1,50,30,50,0
1070 data 3,15, -1,63,21,21,0, -1,63,21,42,0, -1,63,21,63,0
1080 data 3,7, 1,120,45,25,0, 1,120,45,55,0, 1,120,45,85,0
1090 data 2,13, 1,90,35,60,0, 1,90,35,30,0
1100 data 1,4, 1,105,40,70,0
1110 data 1,14, 1,100,64,52,0
1120 data 0
