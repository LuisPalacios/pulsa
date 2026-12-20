# Brief fundacional

Este es el encargo con el que arranca Pulsa, tal como lo escribí. Fija el propósito del proyecto, los dos servidores de partida y lo que debe entregar el documento de diseño, que es el primer trabajo del repositorio. Se conserva en español: lo que cambie después se decide en el documento de diseño.

## El proyecto

Proyecto personal y open source: un cliente de port knocking para Windows, macOS y Linux, en C++ con CMake, residente en la bandeja del sistema (estilo WireGuard/Tailscale), con "click to open/close" por sitio. Configuración en YAML (sitio, puertos, protocolo, cadencia, sondeo), cargada de fichero local o de una URL, típicamente un repositorio privado de GitHub leído con la sesión de gh del PC. Puede haber varias cuentas de gh: la fuente indica cuál usar.

## Punto de partida

Dos servidores de referencia, como ejemplo de lo que hay al otro lado, que el cliente debe abrir:

- **A) nftables nativo:** tres datagramas UDP a puertos secretos, en orden, cada uno a menos de 5 s del anterior; la IP origen queda abierta 12 h; un cuarto puerto en lugar del tercero cierra al instante. Se golpea cada dirección IPv4 e IPv6 del nombre y luego se sondea un puerto TCP protegido.
- **B) knockd clásico:** tres SYN TCP con 1 s entre golpes, solo IPv4, y sondeo TCP.

## Código existente

Estudia estos proyectos, y los que encuentres además, antes de diseñar nada:

- [github.com/jvinet/knock](https://github.com/jvinet/knock)
- [github.com/mrash/fwknop](https://github.com/mrash/fwknop)
- [github.com/mbuesch/letmein](https://github.com/mbuesch/letmein)
- [github.com/mwyvr/knockr](https://github.com/mwyvr/knockr)
- [github.com/greenstatic/openspa](https://github.com/greenstatic/openspa)
- [github.com/eeriedusk/knockles](https://github.com/eeriedusk/knockles)

Puedes clonarlos de forma temporal: fuera del repositorio del proyecto, con el commit anotado, sin subirlos nunca y borrándolos al acabar. Es código ajeno: léelo, y si hay que ejecutarlo, solo dentro de un contenedor.

Para cada uno di, con la licencia leída en su fichero LICENSE y no en una descripción: qué es, y para cuál de estos usos sirve: código que se incorpora, biblioteca que se enlaza, protocolo con el que interoperar, servidor real para las pruebas, idea de diseño o de formato de configuración, o nada.

Distingue siempre idea de código: una idea se toma libremente; el código copiado o enlazado arrastra su licencia y se anota con origen, commit y licencia en un fichero NOTICE.

## El documento de diseño

Todavía no escribas código del proyecto. Entrega primero un documento de diseño que:

1. Parta de fuentes primarias, citadas: los proyectos anteriores, el ejemplo de port knocking de nftables, las especificaciones de bandeja (Shell_NotifyIcon, NSStatusItem, StatusNotifierItem), el manual de gh y el código de WireGuard para Windows y Tailscale para bandeja y cambio de red. Comprueba si el nombre del proyecto está libre.
2. Incluya el modelo de amenazas: qué protege el knock y qué no (repetición, NAT compartido), cómo se guarda el YAML como secreto y qué confianza merece una configuración remota. Elige, entre los protocolos SPA estudiados, cuál sería el segundo modo del cliente y qué exige en el servidor.
3. Defina la arquitectura: núcleo sin interfaz, CLI y bandeja fina; máquina de estados donde "abierto" solo se muestra tras un sondeo que lo confirma; reacción al cambio de red; sin privilegios de administrador.
4. Decida la tecnología de bandeja con un prototipo en los tres sistemas, y proponga el esquema YAML versionado, comparado con los formatos de configuración de los clientes estudiados.
5. Diga cómo se demuestra que funciona sin fiarse del autor: los servidores estudiados corriendo en contenedores como referencia, estado del cortafuegos, sondeo desde una segunda IP, captura de paquetes comparada con el cliente de referencia, pruebas negativas con pérdida y desorden, CI en los tres sistemas, binarios firmados en máquina limpia.
6. Cierre con el plan por fases y las decisiones que me tocan a mí. La primera es la licencia del proyecto, con lo que cada opción permite reutilizar.

Marca como no verificado lo que no hayas podido comprobar en una fuente.
