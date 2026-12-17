# Модуль 5. Задание 3 — Управление светодиодами клавиатуры

**Автор:** Егор Киселёв  
**Среда:** Linux Mint MATE, VirtualBox  
**Версия ядра:** 6.14.0-27-generic  
**Компилятор:** GCC 13.3.0  
**Редактор:** GNU nano 7.2

## Цель работы

Реализовать мигание светодиодов клавиатуры через ioctl с управлением битовой маской через sysfs. Адаптировать примеры `kbleds.c` и `sysfs.c` под установленную версию ядра.

## 1. Подготовка среды

```bash
uname -r
mkdir -p ~/Module5/Task3
cd ~/Module5/Task3
pwd
ls /lib/modules/$(uname -r)/build
cat /sys/class/tty/tty0/active
```

Создан рабочий каталог, проверено наличие заголовочных файлов ядра. Активная консоль — tty7.

![environment](screenshots/01-environment.png)

Проверены экспортируемые символы и наличие обработчика ioctl в заголовочном файле драйвера TTY.

```bash
grep -wE 'fg_console|vc_cons|tty_port_tty_get|tty_kref_put' /lib/modules/$(uname -r)/build/Module.symvers
grep -n 'ioctl' /lib/modules/$(uname -r)/build/include/linux/tty_driver.h
grep -n 'magic' /lib/modules/$(uname -r)/build/include/linux/tty_driver.h
```

![kernel-symbols](screenshots/02-kernel-symbols.png)

## 2. Разработка модуля

```bash
nano kbleds.c
```

![source-open](screenshots/03-source-open.png)

Функция `set_leds()` вызывает обработчик ioctl с командой `KDSETLED`. Константа `BLINK_DELAY` задаёт интервал переключения (около 200 мс), `ALL_LEDS_ON` — маску всех индикаторов, `RESTORE_LEDS` — возврат к обычному режиму клавиатуры.

![source-headers](screenshots/04-source-headers.png)

Функция `my_work_func()` периодически переключает выбранные светодиоды между заданной маской и нулём. Для выполнения используется `delayed_work`, а для синхронизации доступа к маске — mutex.

![source-work](screenshots/05-source-work.png)

Функция `foo_show()` возвращает текущую маску через `sysfs_emit()`.

![source-show](screenshots/06-source-show.png)

Функция `foo_store()` преобразует входную строку в число с помощью `kstrtouint()`, проверяет диапазон 0–7 и вызывает `set_leds()`. Маска изменяется только при успешном вызове. Файл `test` создаётся с правами 0660.

![source-store](screenshots/07-source-store.png)

При загрузке `kbleds_init()` получает ссылку на TTY активной консоли, проверяет доступность управления светодиодами, создаёт объект `systest` и файл `test`, запускает отложенную работу. При ошибке создания объекта или файла освобождаются ранее полученные ресурсы.

![source-init](screenshots/08-source-init.png)

При выгрузке удаляется файл sysfs, синхронно отменяется отложенная работа, выполняется возврат светодиодов к стандартному режиму и освобождаются ссылки на kobject и TTY.

![source-cleanup](screenshots/09-source-cleanup.png)

![source-metadata](screenshots/10-source-metadata.png)

### Исправления исходных примеров

- Убрано обращение к устаревшему полю `tty_driver.magic`.
- Вместо прямого обращения к `port.tty` используется получение ссылки через `tty_port_tty_get()` и освобождение через `tty_kref_put()`.
- Вместо таймера используется `delayed_work` с синхронной отменой при выгрузке.
- Фиксированная маска заменена параметром sysfs; начальное значение — 0.
- Добавлены проверки указателей, результатов ioctl и создания sysfs.
- Вместо `sscanf()` и `sprintf()` используются `kstrtouint()` и `sysfs_emit()`.
- Добавлены проверка диапазона маски, mutex и освобождение ресурсов при ошибках инициализации.
- Внутренние переменные и функции объявлены с `static`.

## 3. Создание Makefile и компиляция

```bash
nano Makefile
```

![makefile-open](screenshots/11-makefile-open.png)

В Makefile указано `obj-m += kbleds.o`, чтобы система сборки ядра сформировала загружаемый модуль. Цель `all` запускает сборку с заголовочными файлами текущего ядра, а `clean` удаляет промежуточные файлы и готовый модуль.

![makefile](screenshots/12-makefile.png)

Для сборки явно указан `x86_64-linux-gnu-gcc-13`, чтобы избежать предупреждения о несовпадении компиляторов. Команда `cat -A` позволяет проверить наличие табуляции (`^I`) перед командами в Makefile:

```bash
cat -A Makefile
```

![makefile-tabs](screenshots/13-makefile-tabs.png)

После очистки выполнена повторная сборка:

```bash
make clean
sleep 5
make
ls -l
```

Получен файл `kbleds.ko`, предназначенный для загрузки в ядро. Очистка и небольшая задержка перед повторной сборкой позволили устранить предупреждения о временных метках файлов. Итоговая сборка прошла без ошибок и предупреждений. Сообщение о пропуске генерации BTF связано с отсутствием `vmlinux` и не является предупреждением компилятора.

![build](screenshots/14-build.png)

## 4. Загрузка модуля

```bash
modinfo kbleds.ko
sudo insmod kbleds.ko
lsmod | grep kbleds
sudo dmesg | tail -n 15
```

Команда `modinfo` выводит сведения о модуле, `insmod` загружает его в ядро, а `lsmod` позволяет проверить загрузку. В журнале ядра появилось сообщение `kbleds: module loaded`, подтверждающее успешную инициализацию.

![load](screenshots/15-load.png)

```bash
ls -l /sys/kernel/systest/
sudo cat /sys/kernel/systest/test
```

При инициализации через `kobject_create_and_add()` создаётся объект `systest`, а через `sysfs_create_file()` — управляющий файл `test`. Чтение этого файла вызывает `foo_show()`, запись — `foo_store()`. Файл создан с правами 0660, начальная маска равна 0, поэтому мигание выключено.

![sysfs](screenshots/16-sysfs.png)

## 5. Проверка работы светодиодов

Каждый бит маски отвечает за отдельный светодиод: 1 (001) — Scroll Lock, 2 (010) — Num Lock, 4 (100) — Caps Lock. Комбинирование битов позволяет управлять несколькими индикаторами одновременно. Значение 7 (111) включает мигание всех трёх, значение 0 выключает их. Отложенная работа `delayed_work` примерно каждые 200 мс переключает состояние индикаторов через ioctl с командой `KDSETLED`.

```bash
echo 1 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
echo 2 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
echo 4 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
echo 7 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
echo 0 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
sudo dmesg | grep kbleds
```

Команды `echo` и `sudo tee` передают маску в sysfs, а `sudo cat` позволяет проверить сохранённое значение. Записанные значения успешно считываются. При проверке наблюдалось мигание индикаторов физической клавиатуры.

![masks](screenshots/17-masks.png)

### Проверка на физической клавиатуре

Фотографии сделаны в момент свечения индикаторов после установки соответствующих масок.

Маска 1 (001) — Scroll Lock.

```bash
echo 1 | sudo tee /sys/kernel/systest/test
```

![Маска 1](screenshots/led-mask-1.webp)

Маска 2 (010) — Num Lock.

```bash
echo 2 | sudo tee /sys/kernel/systest/test
```

![Маска 2](screenshots/led-mask-2.webp)

Маска 4 (100) — Caps Lock.

```bash
echo 4 | sudo tee /sys/kernel/systest/test
```

![Маска 4](screenshots/led-mask-4.webp)

Маска 7 (111) — Num Lock, Caps Lock и Scroll Lock.

```bash
echo 7 | sudo tee /sys/kernel/systest/test
```

![Маска 7](screenshots/led-mask-7.webp)


Проверка оставшихся комбинаций маски: 3 (011), 5 (101) и 6 (110). Эти значения позволяют выбрать пары светодиодов. Чтение файла после каждой записи подтверждает сохранение соответствующей комбинации:

```bash
echo 3 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
echo 5 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
echo 6 | sudo tee /sys/kernel/systest/test
sudo cat /sys/kernel/systest/test
```

![combined-masks](screenshots/18-combined-masks.png)

## 6. Проверка некорректного ввода и прав доступа

```bash
echo 8 | sudo tee /sys/kernel/systest/test
echo -1 | sudo tee /sys/kernel/systest/test
echo 999 | sudo tee /sys/kernel/systest/test
echo abc | sudo tee /sys/kernel/systest/test
```

Функция `kstrtouint()` проверяет возможность преобразования строки в беззнаковое число, после чего выполняется проверка верхней границы маски (7). Значения 8 и 999 выходят за допустимый диапазон, -1 и abc не являются допустимыми беззнаковыми числами. Все некорректные значения отклонены с ошибкой `Invalid argument`.

![invalid-input](screenshots/19-invalid-input.png)

```bash
sudo cat /sys/kernel/systest/test
echo 7 > /sys/kernel/systest/test
echo 0 | sudo tee /sys/kernel/systest/test
```

После некорректного ввода маска осталась равной 6: проверка выполняется до изменения состояния модуля. Запись без необходимых прав отклонена с ошибкой `Permission denied`, что подтверждает действие прав доступа sysfs. В конце проверки записью нуля мигание остановлено.

![permissions](screenshots/20-permissions.png)

## 7. Выгрузка модуля и очистка проекта

```bash
sudo rmmod kbleds
lsmod | grep kbleds
ls -l /sys/kernel/systest/
sudo dmesg | grep kbleds
```

При выгрузке сначала удаляется управляющий файл sysfs, затем `cancel_delayed_work_sync()` отменяет отложенную работу и ожидает завершения выполняющегося обработчика. После этого модуль запрашивает восстановление обычного режима светодиодов и освобождает ссылки на kobject и TTY. Модуль выгружен, каталог sysfs удалён. В журнале появилось сообщение `kbleds: module unloaded`.

![unload](screenshots/21-unload.png)

```bash
make clean
ls -la
```

Команда `make clean` удаляет результаты сборки, оставляя файлы, необходимые для повторной компиляции. После очистки остались исходный файл `kbleds.c` и Makefile.

![clean](screenshots/22-clean.png)

## Вывод

В ходе работы объединены и адаптированы преподавательские примеры `kbleds.c` и `sysfs.c` под ядро Linux 6.14.0-27-generic. Реализовано управление миганием светодиодов клавиатуры через ioctl с записью битовой маски в sysfs. Убрано обращение к устаревшему полю `magic`, добавлено получение и освобождение ссылки на TTY, а таймер заменён на `delayed_work`.

Для повышения надёжности добавлены mutex, проверка указателей и результатов операций, проверка диапазона маски и обработка ошибок инициализации. Для преобразования и вывода значения используются `kstrtouint()` и `sysfs_emit()`. При выгрузке предусмотрены синхронная отмена отложенной работы, восстановление обычного режима светодиодов и освобождение ресурсов.

Проверены запись и чтение всех масок от 0 до 7, отклонение некорректных значений, сохранение предыдущей маски и ограничение прав доступа. Работа индикаторов физической клавиатуры продемонстрирована фотографиями. Проверены загрузка и выгрузка модуля, удаление интерфейса sysfs и очистка файлов сборки. Итоговая компиляция с GCC 13 выполнена без ошибок и предупреждений. Цель работы достигнута.

## Использованные материалы

- Исходники `kbleds.c` и `sysfs.c` из каталога `files_for_linux/lab3` учебного архива.
- https://pastebin.com/r46SDJzs
- https://pastebin.com/qEKTZZcB
