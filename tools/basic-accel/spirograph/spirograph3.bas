1 rem c64 multicolor spirograph: three random designs a pass, q quits
10 t=0:u=0:v=0:x=0:y=0:by=0:i=0:rm=0:e=0:d=0:k=0:p1=0:p2=0:p3=0:p4=0
20 dim n(3),p(3),q(2),r(2),s(2),w(2),h(2),z(2),c(2),cl(10)
30 for i=0 to 3:n(i)=255-3*4^(3-i):next
40 for i=0 to 10:read cl(i):next
50 data 1,2,3,4,5,7,8,10,13,14,15
60 x=rnd(-ti)
70 poke 53280,0:poke 53281,0
80 poke 53265,peek(53265) or 32:poke 53272,peek(53272) or 8:poke 53270,peek(53270) or 16
90 ps=0:sd=0
100 rem one pass: three colors, three designs
110 c(0)=cl(int(rnd(1)*11))
120 c(1)=cl(int(rnd(1)*11)):if c(1)=c(0) then 120
130 c(2)=cl(int(rnd(1)*11)):if c(2)=c(0) or c(2)=c(1) then 130
140 for j=0 to 2:gosub 600:next j
150 for i=8192 to 16191:poke i,0:next
160 cc=c(0)*16+c(1):for i=1024 to 2023:poke i,cc:next
170 for i=55296 to 56295:poke i,c(2):next
180 t0=ti
190 for j=0 to 2:gosub 300:next j
200 ps=ps+1:tm=ti-t0:sd=sd+tm
210 wt=ti+180
220 get a$:if a$="q" then 500
230 if a$="" and ti<wt then 220
240 goto 100
300 rem draw design j in pixel bits j+1
310 rm=r(j)-q(j)*s(j):d=w(j):e=q(j)*d:k=rm/s(j):sc=115*z(j)/(abs(rm)+d)
320 g=r(j):f=s(j)
330 if f then i=g-int(g/f)*f:g=f:f=i:goto 330
340 te=6.2831853*s(j)/g:dt=1.6/(sc*(abs(rm)+d*abs(k)))
350 a=h(j)*3.14159265/180:p1=sc*cos(a)/2:p2=sc*sin(a)/2:p3=1.7*p2:p4=1.7*p1
360 for i=0 to 3:p(i)=(j+1)*4^(3-i):next
370 for t=0 to te step dt
380 u=rm*cos(t)+e*cos(k*t):v=rm*sin(t)-d*sin(k*t)
390 x=80+u*p1-v*p2:y=100+u*p3+v*p4
400 by=8192+(y and 248)*40+(x and 252)*2+(y and 7):i=x and 3
410 poke by,(peek(by) and n(i)) or p(i)
420 next t:return
500 poke 53270,200:poke 53265,27:poke 53272,21:poke 53281,6:poke 53280,14
510 print chr$(147);ps;"passes,";sd;"jiffies drawing"
520 if ps then print "average";int(sd/ps);"jiffies a pass"
530 print "last pass: type ring wheel pen angle size color"
540 for j=0 to 2:print q(j);r(j);s(j);w(j);h(j);int(z(j)*100);c(j):next
550 end
600 rem pick design j: type (1 hypo, -1 epi), ring, wheel, pen, angle, size
610 q(j)=1:if rnd(1)<.35 then q(j)=-1
620 if q(j)=1 then r(j)=int(50+rnd(1)*70):s(j)=int(12+rnd(1)*(r(j)-20))
630 if q(j)=-1 then r(j)=int(30+rnd(1)*50):s(j)=int(10+rnd(1)*40)
640 g=r(j):f=s(j)
650 if f then i=g-int(g/f)*f:g=f:f=i:goto 650
660 if s(j)/g>12 or r(j)/g<3 then 610
670 w(j)=int(s(j)*(.3+rnd(1))):h(j)=int(rnd(1)*360):z(j)=.55+rnd(1)*.45
680 rm=r(j)-q(j)*s(j):k=abs(rm/s(j)):d=w(j)
690 if 6.2831853*s(j)/g*115*z(j)*(abs(rm)+d*k)/(abs(rm)+d)/1.6>5000 then 610
700 return
