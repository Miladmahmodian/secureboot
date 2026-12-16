################################################################################
# Automatically-generated file. Do not edit!
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../src/device.c \
../src/flash_file.c \
../src/image.c \
../src/main.c \
../src/meta.c 

C_DEPS += \
./src/device.d \
./src/flash_file.d \
./src/image.d \
./src/main.d \
./src/meta.d 

OBJS += \
./src/device.o \
./src/flash_file.o \
./src/image.o \
./src/main.o \
./src/meta.o 


# Each subdirectory must supply rules for building sources it contributes
src/%.o: ../src/%.c src/subdir.mk
	@echo 'Building file: $<'
	@echo 'Invoking: GCC C Compiler'
	gcc -I"/home/saa/eclipse-workspace/secureboot/include" -O0 -g3 -Wall -c -fmessage-length=0 -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" -o "$@" "$<"
	@echo 'Finished building: $<'
	@echo ' '


clean: clean-src

clean-src:
	-$(RM) ./src/device.d ./src/device.o ./src/flash_file.d ./src/flash_file.o ./src/image.d ./src/image.o ./src/main.d ./src/main.o ./src/meta.d ./src/meta.o

.PHONY: clean-src

