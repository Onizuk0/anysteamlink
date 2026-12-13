#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstdint>
namespace asl {
using Socket=std::intptr_t;
constexpr uint16_t steam_port=27036;
constexpr int datagram_flags=SOCK_DGRAM, send_flags=0;
inline bool selectable_socket(Socket fd) {
    u_long nonblocking=1;
    if (ioctlsocket(fd,FIONBIO,&nonblocking)!=0) return false;
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
    BOOL report_connreset=FALSE;
    DWORD returned=0;
    WSAIoctl(fd,SIO_UDP_CONNRESET,&report_connreset,sizeof(report_connreset),nullptr,0,&returned,nullptr,nullptr);
    return true;
}
inline void close_socket(Socket fd) { closesocket(fd); }
inline int setsockopt(Socket fd,int level,int name,const int* value,int length) {
    return ::setsockopt(fd,level,name,reinterpret_cast<const char*>(value),length);
}
inline int sendto(Socket fd,const uint8_t* bytes,size_t length,int flags,const sockaddr* address,int size) {
    const int result=::sendto(fd,reinterpret_cast<const char*>(bytes),int(length),flags,address,size);
    if (result==SOCKET_ERROR) errno=WSAGetLastError()==WSAEWOULDBLOCK?EAGAIN:EIO;
    return result;
}
inline int recvfrom(Socket fd,uint8_t* bytes,size_t length,int flags,sockaddr* address,int* size) {
    return ::recvfrom(fd,reinterpret_cast<char*>(bytes),int(length),flags,address,size);
}
}
#else
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <unistd.h>
namespace asl {
using Socket=int;
constexpr int datagram_flags=SOCK_DGRAM|SOCK_CLOEXEC, send_flags=MSG_DONTWAIT;
inline bool selectable_socket(Socket fd) { return fd<FD_SETSIZE; }
inline void close_socket(Socket fd) { close(fd); }
}
#endif
