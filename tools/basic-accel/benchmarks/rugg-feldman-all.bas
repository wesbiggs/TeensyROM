90 print"starting rugg/feldman benchmarks":poke 49152,0:poke 49153,-22*(peek(53297)<255):if peek(49153) then poke 53297,0
100 ti$="000000"
120 for k=1 to 1000
130 next k
150 t=ti:poke 832,t and 255:poke 833,t/256:clr
200 ti$="000000"
220 k=0
230 k=k+1
240 if k<1000 then 230
260 t=ti:poke 834,t and 255:poke 835,t/256:clr
300 ti$="000000"
320 k=0
330 k=k+1
340 a=k/k*k+k-k
350 if k<1000 then 330
370 t=ti:poke 836,t and 255:poke 837,t/256:clr
400 ti$="000000"
420 k=0
430 k=k+1
440 a=k/2*3+4-5
450 if k<1000 then 430
470 t=ti:poke 838,t and 255:poke 839,t/256:clr
500 ti$="000000"
520 k=0
530 k=k+1
540 a=k/2*3+4-5
550 gosub 590
560 if k<1000 then 530
580 t=ti:poke 840,t and 255:poke 841,t/256:clr:goto 600
590 return
600 ti$="000000"
620 k=0
630 dim m(5)
640 k=k+1
650 a=k/2*3+4-5
660 gosub 695
670 for l=1 to 5
675 next l
680 if k<1000 then 640
690 t=ti:poke 842,t and 255:poke 843,t/256:clr:goto 700
695 return
700 ti$="000000"
720 k=0
730 dim m(5)
740 k=k+1
750 a=k/2*3+4-5
760 gosub 795
770 for l=1 to 5
775 m(l)=a
780 next l
785 if k<1000 then 740
790 t=ti:poke 844,t and 255:poke 845,t/256:clr:goto 800
795 return
800 ti$="000000"
820 k=0
830 k=k+1
840 a=k^2
850 b=log(k)
860 c=sin(k)
870 if k<1000 then 830
890 t=ti:poke 846,t and 255:poke 847,t/256:clr
900 r=peek(49152):for n=0 to 15:poke 49160+r*16+n,peek(832+n):next
905 s$="max":if r<22 then for n=0 to r:read m:next:s$=mid$(str$(m),2)+"x"
910 t=0:print s$;":";:for n=0 to 7:a=49160+r*16+2*n:j=peek(a)+256*peek(a+1):t=t+j
915 print" "mid$(str$(j),2);:next:print", total "mid$(str$(t),2)
920 if r=0 then poke 830,t and 255:poke 831,t/256
925 r=r+1:poke 49152,r:if r>peek(49153) then 990
930 if r>21 then 935
931 s=r:if r>15 then s=16*r-225
932 poke 53297,s:for w=1 to 50:next:clr:goto 100
935 poke 53297,127:for w=1 to 50:next:clr:goto 100
940 data 1,2,3,4,5,6,8,10,12,14,16,20,24,32,40,48,64,80,96,128,160,192
990 poke 828,1
