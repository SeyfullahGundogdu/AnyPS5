# libSceLibreSsl3

## remove U1dQZ1rXHdA

## add Functional

- [SSL_get_peer_quic_transport_params](../../../core/libs/prx/libSceLibreSsl3/AdditionalExports.cpp) (libSceLibreSsl3) - always reports no peer transport parameters (a null pointer and length 0), which LibreSSL 4.0 `ssl_lib.c` also reports before a QUIC handshake has received them: the peer's parameters arrive only through `SSL_provide_quic_data`, which still throws, and the console's offset of the stored parameters in the `s3` state is not modeled. A null `SSL` throws; LibreSSL dereferences it. Not checked on a console. Closes when: QUIC handshake data is processed and the received parameters are stored and returned.
