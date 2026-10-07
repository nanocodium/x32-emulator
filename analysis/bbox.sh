#!/bin/sh
cd /mnt/d/x32/analysis
pdftotext -bbox instgrp2.pdf instgrp2.xml
printf 'xml %s\n' "$(wc -c < instgrp2.xml)"
pdftotext -bbox instgrp3.pdf instgrp3.xml
printf 'xml3 %s\n' "$(wc -c < instgrp3.xml)"
pdftotext -bbox instgrp4.pdf instgrp4.xml
printf 'xml4 %s\n' "$(wc -c < instgrp4.xml)"
