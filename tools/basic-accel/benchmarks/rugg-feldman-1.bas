90 ti$="000000"
100 print"s"
200 for k=1 to 1000
300 next k
400 print"e"
500 t=ti:poke 830,t and 255:poke 831,int(t/256):poke 828,1:end
