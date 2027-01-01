5 ti$ = "000000"
10 rem c64 hi-res spirograph
20 poke 53265,peek(53265) or 32 : rem bitmap mode on
30 poke 53272,peek(53272) or 8  : rem bitmap at 8192
40 for i=1024 to 2023:poke i,16:next : rem white on black
50 for i=8192 to 16191:poke i,0:next : rem clear bitmap
60 r1=55 : r2=33 : d=45
70 k=(r1-r2)/r2
80 for t=0 to 38 step 0.02
90 x=int(160+(r1-r2)*cos(t)+d*cos(k*t))
100 y=int(100+0.85*((r1-r2)*sin(t)-d*sin(k*t)))
110 if x<0 or x>319 or y<0 or y>199 then 150
120 by=8192+int(y/8)*320+int(x/8)*8+(y and 7)
130 bi=2^(7-(x and 7))
140 poke by,peek(by) or bi
150 next t
160 tt = ti
165 get a$:if a$="" then 165
170 poke 53265,27:poke 53272,21 : rem restore text screen
175 print chr$(147);tt;"jiffies total"
