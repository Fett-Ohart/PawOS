/* PawOS 3D test: a spinning cube through plain Vulkan. GPL-2.0-or-later, Rune Paw. */
#define VK_USE_PLATFORM_WIN32_KHR
#include "common.h"
#include <vulkan/vulkan.h>
#include "vs.h"
#include "fs.h"
#define T(x) do{VkResult r_=(x);if(r_<0){say("FAILED %s = %d ",#x,r_);return fail();}}while(0)
int main(int ac,char**av){int secs=ac>1?atoi(av[1]):0;AddVectoredExceptionHandler(1,crash);atexit(bye);uint32_t n,i;
 say("vkcube: start, its libraries are loaded");HWND w=window("Vulkan cube",480,360);step("Loading the graphics driver");
 VkApplicationInfo ai={VK_STRUCTURE_TYPE_APPLICATION_INFO,0,"vkcube",1,"paw",1,VK_API_VERSION_1_3};
 const char*ie[]={"VK_KHR_surface","VK_KHR_win32_surface"},*de[]={"VK_KHR_swapchain"};
 VkInstanceCreateInfo ii={VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,0,0,&ai,0,0,2,ie};VkInstance in;T(vkCreateInstance(&ii,0,&in));say("instance made");
 VkPhysicalDevice pd=0,pds[8];n=8;T(vkEnumeratePhysicalDevices(in,&n,pds));VkPhysicalDeviceProperties pp;
 for(i=0;i<n&&!pd;i++){vkGetPhysicalDeviceProperties(pds[i],&pp);if(strstr(pp.deviceName,wanted()))pd=pds[i];else say("passed over: %s",pp.deviceName);}if(!pd){say("FAILED no device");return fail();}
 say("device: %s, Vulkan %u.%u.%u",pp.deviceName,VK_VERSION_MAJOR(pp.apiVersion),VK_VERSION_MINOR(pp.apiVersion),VK_VERSION_PATCH(pp.apiVersion));
 float pr=1;VkDeviceQueueCreateInfo qi={VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,0,0,0,1,&pr};
 VkPhysicalDeviceVulkan13Features f13={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};f13.dynamicRendering=1;
 VkDeviceCreateInfo di={VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,&f13,0,1,&qi,0,0,1,de};VkDevice d;T(vkCreateDevice(pd,&di,0,&d));say("device opened");VkQueue q;vkGetDeviceQueue(d,0,0,&q);
 step("Preparing the picture");VkWin32SurfaceCreateInfoKHR si={VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,0,0,GetModuleHandleA(0),w};VkSurfaceKHR s;T(vkCreateWin32SurfaceKHR(in,&si,0,&s));
 VkSurfaceCapabilitiesKHR sc;T(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd,s,&sc));VkSurfaceFormatKHR sf[16];n=16;T(vkGetPhysicalDeviceSurfaceFormatsKHR(pd,s,&n,sf));VkExtent2D e=sc.currentExtent;
 uint32_t mi=sc.minImageCount<3?3:sc.minImageCount;if(sc.maxImageCount&&mi>sc.maxImageCount)mi=sc.maxImageCount;
 VkSwapchainCreateInfoKHR ci={VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,0,0,s,mi,sf[0].format,sf[0].colorSpace,e,1,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,0,0,0,sc.currentTransform,VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,VK_PRESENT_MODE_FIFO_KHR,1,0};
 VkSwapchainKHR sw;T(vkCreateSwapchainKHR(d,&ci,0,&sw));VkImage im[8];n=8;T(vkGetSwapchainImagesKHR(d,sw,&n,im));say("window %ux%u, %u pictures",e.width,e.height,n);VkImageView iv[8];
 for(i=0;i<n;i++){VkImageViewCreateInfo v={VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,0,0,im[i],VK_IMAGE_VIEW_TYPE_2D,sf[0].format,{0},{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};T(vkCreateImageView(d,&v,0,&iv[i]));}
 VkShaderModule vm,fm;VkShaderModuleCreateInfo mi1={VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,0,0,sizeof vs_spv,vs_spv},mi2={VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,0,0,sizeof fs_spv,fs_spv};T(vkCreateShaderModule(d,&mi1,0,&vm));T(vkCreateShaderModule(d,&mi2,0,&fm));
 VkPushConstantRange pc={VK_SHADER_STAGE_VERTEX_BIT,0,64};VkPipelineLayoutCreateInfo li={VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,0,0,0,0,1,&pc};VkPipelineLayout pl;T(vkCreatePipelineLayout(d,&li,0,&pl));
 VkPipelineShaderStageCreateInfo st[2]={{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,0,0,VK_SHADER_STAGE_VERTEX_BIT,vm,"main"},{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,0,0,VK_SHADER_STAGE_FRAGMENT_BIT,fm,"main"}};
 VkPipelineVertexInputStateCreateInfo vi={VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};VkPipelineInputAssemblyStateCreateInfo ia={VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,0,0,VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
 VkViewport vp={0,0,e.width,e.height,0,1};VkRect2D sr={{0,0},e};VkPipelineViewportStateCreateInfo vs={VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,0,0,1,&vp,1,&sr};
 /* One closed convex shape: hiding the back sides is enough, so no depth buffer. */
 VkPipelineRasterizationStateCreateInfo rs={VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,0,0,0,0,VK_POLYGON_MODE_FILL,VK_CULL_MODE_BACK_BIT,VK_FRONT_FACE_COUNTER_CLOCKWISE,0,0,0,0,1};
 VkPipelineMultisampleStateCreateInfo ms={VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,0,0,VK_SAMPLE_COUNT_1_BIT};VkPipelineColorBlendAttachmentState ba={0};ba.colorWriteMask=15;VkPipelineColorBlendStateCreateInfo cb={VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,0,0,0,0,1,&ba};
 VkPipelineRenderingCreateInfo ri={VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,0,0,1,&sf[0].format};
 VkGraphicsPipelineCreateInfo gi={VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,&ri,0,2,st,&vi,&ia,0,&vs,&rs,&ms,0,&cb,0,pl};VkPipeline gp;T(vkCreateGraphicsPipelines(d,0,1,&gi,0,&gp));say("shaders compiled");
 VkCommandPoolCreateInfo cpi={VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,0,VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};VkCommandPool cp;T(vkCreateCommandPool(d,&cpi,0,&cp));VkCommandBufferAllocateInfo ca={VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,0,cp,0,1};VkCommandBuffer c;T(vkAllocateCommandBuffers(d,&ca,&c));
 VkSemaphoreCreateInfo smi={VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};VkSemaphore a,done[8];VkFence f;VkFenceCreateInfo fi={VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};T(vkCreateSemaphore(d,&smi,0,&a));for(i=0;i<n;i++)T(vkCreateSemaphore(d,&smi,0,&done[i]));T(vkCreateFence(d,&fi,0,&f));
 step("Waiting for the first picture");double t0=now();int frames=0;
 while(!quit&&(!secs||frames<4||now()-t0<secs)){pump();T(vkAcquireNextImageKHR(d,sw,~0ull,a,0,&i));VkCommandBufferBeginInfo bi={VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};T(vkBeginCommandBuffer(c,&bi));
  VkImageMemoryBarrier b={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,0,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,-1,-1,im[i],{1,0,1,0,1}};vkCmdPipelineBarrier(c,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,0,0,0,0,1,&b);
  VkRenderingAttachmentInfo at={VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,0,iv[i],VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,0,0,0,VK_ATTACHMENT_LOAD_OP_CLEAR,VK_ATTACHMENT_STORE_OP_STORE,{{{.03f,.04f,.10f,1}}}};VkRenderingInfo rd={VK_STRUCTURE_TYPE_RENDERING_INFO,0,0,sr,1,0,1,&at};
  float m[16];matrix(m,now()-t0,(float)e.width/e.height,-1);vkCmdBeginRendering(c,&rd);vkCmdBindPipeline(c,0,gp);vkCmdPushConstants(c,pl,1,0,64,m);vkCmdDraw(c,36,1,0,0);vkCmdEndRendering(c);
  b.srcAccessMask=b.dstAccessMask;b.dstAccessMask=0;b.oldLayout=b.newLayout;b.newLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;vkCmdPipelineBarrier(c,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,0,0,0,0,0,1,&b);T(vkEndCommandBuffer(c));
  VkPipelineStageFlags ws=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;VkSubmitInfo su={VK_STRUCTURE_TYPE_SUBMIT_INFO,0,1,&a,&ws,1,&c,1,&done[i]};T(vkQueueSubmit(q,1,&su,f));VkPresentInfoKHR pi={VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,0,1,&done[i],1,&sw,&i};T(vkQueuePresentKHR(q,&pi));
  T(vkWaitForFences(d,1,&f,1,~0ull));vkResetFences(d,1,&f);if(++frames==4){first_picture();t0=now();}timing(w,"Vulkan cube");}
 vkDeviceWaitIdle(d);return ended("vkcube",frames);}
