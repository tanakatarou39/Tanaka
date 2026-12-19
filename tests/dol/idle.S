# Smallest possible program: spin forever. Used to check that a video backend
# starts and stops cleanly without any game content.
    .text
    .globl _start
_start:
    b _start
