100 ti$="000000"
110 print"s"
120 for k=1 to 1000
130 next k
140 print"e"
150 t=ti:poke 832,t and 255:poke 833,t/256:clr
200 ti$="000000"
210 print"s"
220 k=0
230 k=k+1
240 if k<1000 then 230
250 print"e"
260 t=ti:poke 834,t and 255:poke 835,t/256:clr
300 ti$="000000"
310 print"s"
320 k=0
330 k=k+1
340 a=k/k*k+k-k
350 if k<1000 then 330
360 print"e"
370 t=ti:poke 836,t and 255:poke 837,t/256:clr
400 ti$="000000"
410 print"s"
420 k=0
430 k=k+1
440 a=k/2*3+4-5
450 if k<1000 then 430
460 print"e"
470 t=ti:poke 838,t and 255:poke 839,t/256:clr
500 ti$="000000"
510 print"s"
520 k=0
530 k=k+1
540 a=k/2*3+4-5
550 gosub 590
560 if k<1000 then 530
570 print"e"
580 t=ti:poke 840,t and 255:poke 841,t/256:clr:goto 600
590 return
600 ti$="000000"
610 print"s"
620 k=0
630 dim m(5)
640 k=k+1
650 a=k/2*3+4-5
660 gosub 695
670 for l=1 to 5
675 next l
680 if k<1000 then 640
685 print"e"
690 t=ti:poke 842,t and 255:poke 843,t/256:clr:goto 700
695 return
700 ti$="000000"
710 print"s"
720 k=0
730 dim m(5)
740 k=k+1
750 a=k/2*3+4-5
760 gosub 795
770 for l=1 to 5
775 m(l)=a
780 next l
785 if k<1000 then 740
787 print"e"
790 t=ti:poke 844,t and 255:poke 845,t/256:clr:goto 800
795 return
800 ti$="000000"
810 print"s"
820 k=0
830 k=k+1
840 a=k^2
850 b=log(k)
860 c=sin(k)
870 if k<1000 then 830
880 print"e"
890 t=ti:poke 846,t and 255:poke 847,t/256:clr
900 t=0:for n=1 to 8:j=peek(830+2*n)+256*peek(831+2*n):t=t+j:print"bm";n;j:next
910 print"total";t:poke 830,t and 255:poke 831,t/256:poke 828,1
