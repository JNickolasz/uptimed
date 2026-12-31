#ifndef  SERVER_H 
#define SERVER_H

#include <stdint.h> 
/* usaremos o uint16_t q tem 16 bits
que é o tamanho exato da porta TCP */

int server_run(uint16_t port);

#endif