90 ti$="000000"
100 print"s"
200 k=0
250 dim m(5)
300 k=k+1
400 a=k/2*3+4-5
450 gosub 820
460 for l=1 to 5
470 m(l)=a
480 next l
500 if k<1000 then 300
600 print"e"
700 t=ti:poke 830,t and 255:poke 831,int(t/256):poke 828,1:end
820 return
