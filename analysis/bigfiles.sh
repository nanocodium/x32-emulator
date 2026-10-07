#!/bin/sh
find /mnt/d/x32 -type f -size +50M -print0 | xargs -0 ls -lh
