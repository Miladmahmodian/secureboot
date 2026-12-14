################################################################################
# Automatically-generated file. Do not edit!
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../src/device.c \
../src/flash_file.c \
../src/image.c \
../src/test_flash.c 

C_DEPS += \
./src/device.d \
./src/flash_file.d \
./src/image.d \
./src/test_flash.d 

OBJS += \
./src/device.o \
./src/flash_file.o \
./src/image.o \
./src/test_flash.o 


# Each subdirectory must supply rules for building sources it contributes
src/%.o: ../src/%.c src/subdir.mk
	@echo 'Building file: $<'
	@echo 'Invoking: GCC C Compiler'
	gcc -I"/home/saa/eclipse-workspace/secureboot/include" -O0 -g3 -Wall -c -fmessage-length=0 -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" -o "$@" "$<"
	@echo 'Finished building: $<'
	@echo ' '


clean: clean-src

clean-src:
	-$(RM) ./src/device.d ./src/device.o ./src/flash_file.d ./src/flash_file.o ./src/image.d ./src/image.o ./src/test_flash.d ./src/test_flash.o

.PHONY: clean-src

