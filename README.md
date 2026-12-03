# TopPin

TopPin es una utilidad nativa para Windows que mantiene la ventana activa por encima de las ventanas normales con un atajo global. Está escrita en C con Win32 y funciona por eventos, sin consultar periódicamente el teclado ni las ventanas.

## Uso

1. Abre **TopPin** desde Inicio. La aplicación muestra un aviso con el atajo activo y añade su icono al área de notificación, que Windows puede agrupar bajo la flecha de iconos ocultos.
2. Pulsa **Ctrl + Alt + T** para anclar la ventana activa. Puedes anclar varias ventanas de forma independiente. Vuelve a pulsar el atajo sobre una de ellas para desanclarla.
3. Haz clic derecho en el icono para elegir **Cambiar atajo** o **Salir**. Al salir, TopPin desancla las ventanas que dejó fijadas y conserva tu atajo para la siguiente sesión.

El borde azul identifica las ventanas ancladas incluso cuando cambia el foco. Sigue a la ventana al moverla o cambiar su tamaño, se oculta al minimizarla y reaparece al restaurarla. Puedes hacer clic a través del borde.

## Compilar e instalar

Necesitas Windows 10 u 11 de 64 bits y uno de los siguientes compiladores. Ejecuta los comandos desde la raíz del repositorio.

### LLVM-MinGW

Descarga y extrae el paquete `ucrt-x86_64.zip`. Sustituye la ruta de ejemplo por la carpeta `bin` que contiene `clang.exe`. [Descargas oficiales de LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases/latest)

```powershell
.\build.ps1 -LlvmMingwBin 'D:\Tools\llvm-mingw-20261202-ucrt-x86_64\bin'
```

### MSVC

Instala Visual Studio o Visual Studio Build Tools con las herramientas de escritorio de C++ y el SDK de Windows. Abre **Developer PowerShell for VS** con destino x64.

```powershell
.\build.ps1
```

### Ejecutar o instalar

El ejecutable queda en `build\TopPin.exe`. Puedes abrirlo directamente o ejecutar el instalador para añadir **TopPin** a Inicio para tu usuario.

```powershell
.\install.ps1
```

La instalación copia el programa a `%LOCALAPPDATA%\Programs\TopPin`. Para actualizar una instalación existente, cierra TopPin antes de ejecutar el instalador otra vez.

Si PowerShell bloquea los scripts, puedes ejecutarlos con `powershell.exe -NoProfile -ExecutionPolicy Bypass -File` seguido de la ruta del script y sus argumentos. Esto aplica solo a ese proceso.

## Rendimiento

La compilación de referencia con LLVM-MinGW ocupa **46,5 KiB**. Para medir CPU y memoria en tu equipo, abre TopPin y déjalo inactivo durante los 60 segundos del siguiente comando. El porcentaje de CPU se expresa con respecto a la capacidad total del equipo.

```powershell
$process = Get-Process TopPin -ErrorAction Stop
$startCpu = $process.TotalProcessorTime.TotalSeconds
$sample = [Diagnostics.Stopwatch]::StartNew()
Start-Sleep -Seconds 60
$process.Refresh()
[pscustomobject]@{
    CPUPercent = 100 * ($process.TotalProcessorTime.TotalSeconds - $startCpu) /
        ($sample.Elapsed.TotalSeconds * [Environment]::ProcessorCount)
    PrivateMiB = [math]::Round($process.PrivateMemorySize64 / 1MB, 2)
    WorkingSetMiB = [math]::Round($process.WorkingSet64 / 1MB, 2)
    ExecutableBytes = (Get-Item -LiteralPath $process.Path).Length
}
```
