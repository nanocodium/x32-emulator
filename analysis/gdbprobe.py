import socket
s = socket.create_connection(('127.0.0.1', 1234), timeout=3)
print('gdb reachable')
s.close()
