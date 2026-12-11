################################################################################
# Automatically-generated file. Do not edit!
# Toolchain: GNU Tools for STM32 (14.3.rel1)
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../App/Src/cdc_adc.c \
../App/Src/cdc_comm.c \
../App/Src/cdc_diag.c \
../App/Src/cdc_protocol.c \
../App/Src/cdc_sim.c \
../App/Src/cdc_stream_parser.c \
../App/Src/uart_transport.c \
../App/Src/vehicle_adc.c \
../App/Src/vehicle_state.c 

OBJS += \
./App/Src/cdc_adc.o \
./App/Src/cdc_comm.o \
./App/Src/cdc_diag.o \
./App/Src/cdc_protocol.o \
./App/Src/cdc_sim.o \
./App/Src/cdc_stream_parser.o \
./App/Src/uart_transport.o \
./App/Src/vehicle_adc.o \
./App/Src/vehicle_state.o 

C_DEPS += \
./App/Src/cdc_adc.d \
./App/Src/cdc_comm.d \
./App/Src/cdc_diag.d \
./App/Src/cdc_protocol.d \
./App/Src/cdc_sim.d \
./App/Src/cdc_stream_parser.d \
./App/Src/uart_transport.d \
./App/Src/vehicle_adc.d \
./App/Src/vehicle_state.d 


# Each subdirectory must supply rules for building sources it contributes
App/Src/%.o App/Src/%.su App/Src/%.cyclo: ../App/Src/%.c App/Src/subdir.mk
	arm-none-eabi-gcc "$<" -mcpu=cortex-m4 -std=gnu11 -g3 -DDEBUG -DUSE_HAL_DRIVER -DSTM32F446xx -c -I../Core/Inc -I"C:/Users/garit/Downloads/CockpitDomainController-adc/CockpitDomainController/Middlewares/Third_Party/FreeRTOS/Source/portable/GCC/ARM_CM4F" -I"C:/Users/garit/Downloads/CockpitDomainController-adc/CockpitDomainController/App/Inc" -I"C:/Users/garit/Downloads/CockpitDomainController-adc/CockpitDomainController/Middlewares/Third_Party/FreeRTOS/Source/include" -I../Drivers/STM32F4xx_HAL_Driver/Inc -I../Drivers/STM32F4xx_HAL_Driver/Inc/Legacy -I../Drivers/CMSIS/Device/ST/STM32F4xx/Include -I../Drivers/CMSIS/Include -O0 -ffunction-sections -fdata-sections -Wall -fstack-usage -fcyclomatic-complexity -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" --specs=nano.specs -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb -o "$@"

clean: clean-App-2f-Src

clean-App-2f-Src:
	-$(RM) ./App/Src/cdc_adc.cyclo ./App/Src/cdc_adc.d ./App/Src/cdc_adc.o ./App/Src/cdc_adc.su ./App/Src/cdc_comm.cyclo ./App/Src/cdc_comm.d ./App/Src/cdc_comm.o ./App/Src/cdc_comm.su ./App/Src/cdc_diag.cyclo ./App/Src/cdc_diag.d ./App/Src/cdc_diag.o ./App/Src/cdc_diag.su ./App/Src/cdc_protocol.cyclo ./App/Src/cdc_protocol.d ./App/Src/cdc_protocol.o ./App/Src/cdc_protocol.su ./App/Src/cdc_sim.cyclo ./App/Src/cdc_sim.d ./App/Src/cdc_sim.o ./App/Src/cdc_sim.su ./App/Src/cdc_stream_parser.cyclo ./App/Src/cdc_stream_parser.d ./App/Src/cdc_stream_parser.o ./App/Src/cdc_stream_parser.su ./App/Src/uart_transport.cyclo ./App/Src/uart_transport.d ./App/Src/uart_transport.o ./App/Src/uart_transport.su ./App/Src/vehicle_adc.cyclo ./App/Src/vehicle_adc.d ./App/Src/vehicle_adc.o ./App/Src/vehicle_adc.su ./App/Src/vehicle_state.cyclo ./App/Src/vehicle_state.d ./App/Src/vehicle_state.o ./App/Src/vehicle_state.su

.PHONY: clean-App-2f-Src

