# reads align.exe's output: how far is each hitbox outline from where the sprite says it has to be? (sprite 16x16, hitbox 24x24, same centre)
use strict; my $s=shift; my(@e,%n);
while(<STDIN>){ my @v=split; my $f=shift @v; for my $m(0,1){ my @b=@v[8*$m..8*$m+7]; next if !$b[0]||grep{$_<0}@b[4..7];
  my $dx=($b[4]+$b[6]-$b[0]-$b[2])/2; my $dy=($b[5]+$b[7]-$b[1]-$b[3])/2; next if abs($b[6]-$b[4]-24*$s)>5||abs($b[7]-$b[5]-24*$s)>5; push @e,[($dx*$dx+$dy*$dy)**.5,$f,$dx,$dy,$b[6]-$b[4],$b[7]-$b[5]]; } }
my @d=sort{$a->[0]<=>$b->[0]}@e; my $k=@d; my($mx,$my,$w,$h)=(0)x4; for(@e){$mx+=$_->[2]/$k;$my+=$_->[3]/$k;$w+=$_->[4]/$k;$h+=$_->[5]/$k}
printf "outline vs sprite, %d checks: mean %.2f,%.2f px; distance median %.2f p95 %.2f p99 %.2f max %.2f px (frame %d); size %.1f x %.1f, expected %.1f\n",$k,$mx,$my,$d[$k/2][0],$d[$k*.95][0],$d[$k*.99][0],$d[-1][0],$d[-1][1],$w,$h,24*$s;
