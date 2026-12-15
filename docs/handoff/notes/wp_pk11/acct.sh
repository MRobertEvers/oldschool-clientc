cd ~/mi-pk11/src
B=build_mipk11_opt
D=$PWD/$B/tmp/accounts_dbg_$$
mkdir -p $D; cp editor/live/test/mock_control_peer.py $D/
gdb -batch -ex run -ex bt --args ./$B/accounts_test $D $D/mock_control_peer.py /home/mrobe/mi-pk11 2>&1 | tail -30
