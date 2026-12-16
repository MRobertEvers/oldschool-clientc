S=$1
cd ~/mi-pk9 && python3 $S/qcc_all.py > build/qcc_new.txt 2>&1
for f in check_quest_combat_contract.py config_text.py home_blocks.py; do cp tools/$f ~/pk9old/tools/$f; done
cd ~/pk9old && sed 's#/home/mrobe/mi-pk9#/home/mrobe/pk9old#' $S/qcc_all.py > /tmp/qcc_old.py && python3 /tmp/qcc_old.py > ~/mi-pk9/build/qcc_old.txt 2>&1
cd ~/mi-pk9/build; echo new $(grep -c FINDING qcc_new.txt) old $(grep -c FINDING qcc_old.txt)
sort -u qcc_new.txt > n.s; sort -u qcc_old.txt > o.s; echo only-new $(comm -23 n.s o.s | wc -l) only-old $(comm -13 n.s o.s | wc -l)
