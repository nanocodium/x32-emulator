#!/bin/sh
grep -n -i 'table 4-38' /mnt/d/x32/analysis/prm.txt | head
grep -n '0101.*1101\|cond.*=.*13\|13.*TF\|TF.*13' /mnt/d/x32/analysis/prm.txt | head
